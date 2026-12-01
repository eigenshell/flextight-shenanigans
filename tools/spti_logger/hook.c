/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <windows.h>

#include "fmt.h"

#ifdef _WIN64
#error "ft_hook must be built 32-bit (FlexColor is a 32-bit app)"
#endif

#define FT_LOG_NAME "flextrace_ioctl.jsonl"
#define FT_PAYLOAD_SIDECAR_NAME "flextrace_bufs.bin"
#define TRAMPOLINE_BYTES 64

#define X86_JMP_REL32_OPCODE 0xE9
#define X86_CALL_REL32_OPCODE 0xE8
#define X86_JMP_REL32_BYTES 5
#define STOLEN_PROLOGUE_BYTES 5
#define TRAMPOLINE_JMP_BACK_OPCODE_AT STOLEN_PROLOGUE_BYTES
#define TRAMPOLINE_JMP_BACK_REL32_AT (TRAMPOLINE_JMP_BACK_OPCODE_AT + 1)

typedef BOOL(WINAPI* DeviceIoControl_fn)(HANDLE hDevice, DWORD dwIoControlCode,
                                         LPVOID lpInBuffer, DWORD nInBufferSize,
                                         LPVOID lpOutBuffer,
                                         DWORD nOutBufferSize,
                                         LPDWORD lpBytesReturned,
                                         LPOVERLAPPED lpOverlapped);

static DeviceIoControl_fn g_trampoline_to_original;
static int g_is_inside_hook;
static int g_passthru_without_logging;
static int g_log_only_scanner_srbs;
static long g_records_logged;
static CRITICAL_SECTION g_trace_write_lock;
static char g_log_path[MAX_PATH] = FT_LOG_NAME;
static char g_payload_sidecar_path[MAX_PATH] = FT_PAYLOAD_SIDECAR_NAME;
static FILE* g_log_file_kept_open_between_records;
static FILE* g_payload_sidecar_file;
static unsigned long g_call_sequence;

#define FT_QUIET_RECORD_LIMIT 500

#define FT_SCSISCAN_SYS_SRB_IOCTL 0x190012
#define FT_SCSISCAN_SYS_SRB2_IOCTL 0x190022

static void ft_copy(void* dst, const void* src, size_t n) {
  BYTE* d = (BYTE*)dst;
  const BYTE* s = (const BYTE*)src;
  while(n--) *d++ = *s++;
}

static void set_trace_paths_next_to_dll_or_cwd(HINSTANCE hinst) {
  char p[MAX_PATH];
  DWORD n = GetModuleFileNameA(hinst, p, MAX_PATH);
  if(n > 0 && n < MAX_PATH) {
    char* slash = NULL;
    DWORD i;
    for(i = 0; i < n; i++)
      if(p[i] == '\\') slash = p + i;
    if(slash) {
      size_t directory_length_with_backslash = (size_t)(slash - p) + 1;
      size_t j;
      for(j = 0; j < directory_length_with_backslash; j++) {
        g_log_path[j] = p[j];
        g_payload_sidecar_path[j] = p[j];
      }
      for(j = 0; FT_LOG_NAME[j]; j++)
        g_log_path[directory_length_with_backslash + j] = FT_LOG_NAME[j];
      g_log_path[directory_length_with_backslash + j] = '\0';
      for(j = 0; FT_PAYLOAD_SIDECAR_NAME[j]; j++)
        g_payload_sidecar_path[directory_length_with_backslash + j] =
          FT_PAYLOAD_SIDECAR_NAME[j];
      g_payload_sidecar_path[directory_length_with_backslash + j] = '\0';
    }
  }
}

static void write_trace_line_in_one_fwrite(const char* line, size_t len) {
  char full[522];

  if(len + 2 > sizeof full) return;
  ft_copy(full, line, len);
  full[len] = '\n';
  full[len + 1] = '\0';

  EnterCriticalSection(&g_trace_write_lock);
  if(g_log_file_kept_open_between_records) {
    fwrite(full, 1, len + 1, g_log_file_kept_open_between_records);
    fflush(g_log_file_kept_open_between_records);
  }
  LeaveCriticalSection(&g_trace_write_lock);
}
#define SRB_DATA_LENGTH_OFFSET 16
#define SRB_CDB_OPCODE_OFFSET 20
#define SRB_HEADER_BYTES 44
#define SRB_DATA_POINTER_OFFSET 0x36
#define SCSI_READ10_OPCODE 0x28

#define FT_SIDECAR_DUMP_CAP_BYTES 8192

enum sidecar_moment {
  SIDECAR_PRE_CALL = 0,
  SIDECAR_SYNCHRONOUS_ANSWER_AT_RETURN = 1,
  SIDECAR_OVERLAPPED_ANSWER_FINAL_BY_THE_NEXT_SCANNER_SRB = 2
};

enum sidecar_candidate {
  CANDIDATE_SRB_DATA_POINTER_TARGET = 0x36,
  CANDIDATE_DESCRIPTOR_WORD0_TARGET = 0x51,
  CANDIDATE_DESCRIPTOR_WORD1_TARGET = 0x52,
  CANDIDATE_OUT_BUFFER = 0x60
};

static int is_committed_and_readable(const void* ptr, size_t len) {
  MEMORY_BASIC_INFORMATION mbi;
  const BYTE* p = (const BYTE*)ptr;
  size_t off = 0;
  if(ptr == NULL || len == 0) return 0;
  while(off < len) {
    if(VirtualQuery(p + off, &mbi, sizeof mbi) == 0) return 0;
    if(mbi.State != MEM_COMMIT) return 0;
    switch(mbi.Protect & 0xff) {
      case PAGE_READONLY:
      case PAGE_READWRITE:
      case PAGE_WRITECOPY:
      case PAGE_EXECUTE_READ:
      case PAGE_EXECUTE_READWRITE:
      case PAGE_EXECUTE_WRITECOPY:
        break;
      default:
        return 0;
    }
    off += mbi.RegionSize;
  }
  return 1;
}

static void write_sidecar_record_holding_lock(DWORD pid, unsigned long seq,
                                              int when, unsigned char candidate,
                                              const void* ptr, size_t len) {
  unsigned char hdr[12];
  unsigned short stored = (unsigned short)len;
  ft_copy(hdr + 0, &pid, 4);
  ft_copy(hdr + 4, &seq, 4);
  hdr[8] = (unsigned char)when;
  hdr[9] = candidate;
  ft_copy(hdr + 10, &stored, 2);
  fwrite(hdr, 1, sizeof hdr, g_payload_sidecar_file);
  fwrite(ptr, 1, len, g_payload_sidecar_file);
}

static size_t srb_data_length_clamped(const BYTE* srb) {
  DWORD data_length_little_endian;
  size_t data_length_bytes;
  ft_copy(&data_length_little_endian, srb + SRB_DATA_LENGTH_OFFSET, 4);
  data_length_bytes = data_length_little_endian;
  if(data_length_bytes > FT_SIDECAR_DUMP_CAP_BYTES)
    data_length_bytes = FT_SIDECAR_DUMP_CAP_BYTES;
  return data_length_bytes;
}

static void dump_candidates_holding_lock(DWORD pid, unsigned long seq, int when,
                                         void* srb_data_pointer, size_t dlen,
                                         const void* out_buffer,
                                         size_t out_buffer_len) {
  DWORD nested0, nested1;

  if(is_committed_and_readable(srb_data_pointer, dlen))
    write_sidecar_record_holding_lock(pid, seq, when,
                                      CANDIDATE_SRB_DATA_POINTER_TARGET,
                                      srb_data_pointer, dlen);

  if(is_committed_and_readable(srb_data_pointer, 8)) {
    ft_copy(&nested0, (BYTE*)srb_data_pointer + 0, 4);
    ft_copy(&nested1, (BYTE*)srb_data_pointer + 4, 4);
    if(is_committed_and_readable((void*)nested0, dlen))
      write_sidecar_record_holding_lock(pid, seq, when,
                                        CANDIDATE_DESCRIPTOR_WORD0_TARGET,
                                        (void*)nested0, dlen);
    if(is_committed_and_readable((void*)nested1, dlen))
      write_sidecar_record_holding_lock(pid, seq, when,
                                        CANDIDATE_DESCRIPTOR_WORD1_TARGET,
                                        (void*)nested1, dlen);
  }

  if(out_buffer != NULL &&
     out_buffer_len > 0 &&
     out_buffer_len <= FT_SIDECAR_DUMP_CAP_BYTES &&
     is_committed_and_readable(out_buffer, out_buffer_len))
    write_sidecar_record_holding_lock(pid, seq, when, CANDIDATE_OUT_BUFFER,
                                      out_buffer, out_buffer_len);
}

static void dump_payload_candidates(unsigned long seq,
                                    const void* srb_in_buffer,
                                    const void* out_buffer,
                                    size_t out_buffer_len, int when) {
  const BYTE* b = (const BYTE*)srb_in_buffer;
  size_t dlen;
  void* srb_data_pointer = NULL;

  if(!g_payload_sidecar_file) return;
  dlen = srb_data_length_clamped(b);
  if(dlen == 0) return;
  ft_copy(&srb_data_pointer, b + SRB_DATA_POINTER_OFFSET, 4);

  EnterCriticalSection(&g_trace_write_lock);
  if(g_payload_sidecar_file) {
    dump_candidates_holding_lock(GetCurrentProcessId(), seq, when,
                                 srb_data_pointer, dlen, out_buffer,
                                 out_buffer_len);
    fflush(g_payload_sidecar_file);
  }
  LeaveCriticalSection(&g_trace_write_lock);
}

#define FT_OVERLAPPED_CALLS_AWAITING_ANSWER_MAX 64

typedef struct {
  int active;
  unsigned long seq;
  const void* out_buffer;
  size_t out_buffer_len;
  void* srb_data_pointer;
  size_t data_length_bytes;
} overlapped_call_answered_after_return;

static overlapped_call_answered_after_return
  g_overlapped_calls_awaiting_answer[FT_OVERLAPPED_CALLS_AWAITING_ANSWER_MAX];
static unsigned g_overlapped_call_next_slot;

static void remember_overlapped_call_until_the_next_scanner_srb(
  unsigned long seq, const void* out_buffer, size_t out_buffer_len,
  const void* srb_in_buffer) {
  const BYTE* b = (const BYTE*)srb_in_buffer;
  size_t dlen = srb_data_length_clamped(b);
  overlapped_call_answered_after_return* r;

  if(dlen == 0) return;
  EnterCriticalSection(&g_trace_write_lock);
  r = &g_overlapped_calls_awaiting_answer[g_overlapped_call_next_slot];
  r->seq = seq;
  r->out_buffer = out_buffer;
  r->out_buffer_len = out_buffer_len;
  r->data_length_bytes = dlen;
  ft_copy(&r->srb_data_pointer, b + SRB_DATA_POINTER_OFFSET, 4);
  r->active = 1;
  g_overlapped_call_next_slot =
    (g_overlapped_call_next_slot + 1) % FT_OVERLAPPED_CALLS_AWAITING_ANSWER_MAX;
  LeaveCriticalSection(&g_trace_write_lock);
}

static void redump_overlapped_answers_the_app_waited_for_before_this_srb(void) {
  DWORD pid = GetCurrentProcessId();
  unsigned i;

  EnterCriticalSection(&g_trace_write_lock);
  if(g_payload_sidecar_file) {
    for(i = 0; i < FT_OVERLAPPED_CALLS_AWAITING_ANSWER_MAX; i++) {
      overlapped_call_answered_after_return* r =
        &g_overlapped_calls_awaiting_answer[i];
      if(!r->active) continue;
      r->active = 0;
      dump_candidates_holding_lock(
        pid, r->seq, SIDECAR_OVERLAPPED_ANSWER_FINAL_BY_THE_NEXT_SCANNER_SRB,
        r->srb_data_pointer, r->data_length_bytes, r->out_buffer,
        r->out_buffer_len);
    }
    fflush(g_payload_sidecar_file);
  }
  LeaveCriticalSection(&g_trace_write_lock);
}

static int is_logged_code(DWORD code) {
  return !g_log_only_scanner_srbs ||
         code == FT_SCSISCAN_SYS_SRB_IOCTL ||
         code == FT_SCSISCAN_SYS_SRB2_IOCTL;
}

static int is_scanner_srb_other_than_read10(DWORD code, LPVOID in_buffer,
                                            DWORD in_buffer_size) {
  return code == FT_SCSISCAN_SYS_SRB_IOCTL &&
         in_buffer != NULL &&
         in_buffer_size >= SRB_HEADER_BYTES &&
         ((const BYTE*)in_buffer)[SRB_CDB_OPCODE_OFFSET] != SCSI_READ10_OPCODE;
}

static BOOL WINAPI hooked_DeviceIoControl(
  HANDLE hDevice, DWORD dwIoControlCode, LPVOID lpInBuffer, DWORD nInBufferSize,
  LPVOID lpOutBuffer, DWORD nOutBufferSize, LPDWORD lpBytesReturned,
  LPOVERLAPPED lpOverlapped) {
  unsigned char in_head[FT_HEAD_CAPTURE_BYTES];
  unsigned char out_head[FT_HEAD_CAPTURE_BYTES];
  size_t in_head_len = 0, out_head_len = 0;
  BOOL ret;
  DWORD last_error_right_after_call;
  char rec[540];
  int rlen;

  if(g_passthru_without_logging || g_is_inside_hook)
    return g_trampoline_to_original(hDevice, dwIoControlCode, lpInBuffer,
                                    nInBufferSize, lpOutBuffer, nOutBufferSize,
                                    lpBytesReturned, lpOverlapped);

  g_is_inside_hook = 1;
  {
    unsigned long seq = g_call_sequence++;
    int is_dumped_srb =
      g_payload_sidecar_file && is_scanner_srb_other_than_read10(
                                  dwIoControlCode, lpInBuffer, nInBufferSize);

    if(lpInBuffer != NULL &&
       nInBufferSize > 0 &&
       is_logged_code(dwIoControlCode)) {
      in_head_len = nInBufferSize < FT_HEAD_CAPTURE_BYTES
                      ? nInBufferSize
                      : FT_HEAD_CAPTURE_BYTES;
      ft_copy(in_head, lpInBuffer, in_head_len);
    }

    if(is_dumped_srb) {
      redump_overlapped_answers_the_app_waited_for_before_this_srb();
      dump_payload_candidates(seq, lpInBuffer, lpOutBuffer, nOutBufferSize,
                              SIDECAR_PRE_CALL);
    }

    ret = g_trampoline_to_original(hDevice, dwIoControlCode, lpInBuffer,
                                   nInBufferSize, lpOutBuffer, nOutBufferSize,
                                   lpBytesReturned, lpOverlapped);
    last_error_right_after_call = GetLastError();

    if(is_dumped_srb && ret != 0)
      dump_payload_candidates(seq, lpInBuffer, lpOutBuffer, nOutBufferSize,
                              SIDECAR_SYNCHRONOUS_ANSWER_AT_RETURN);
    if(is_dumped_srb &&
       ret == 0 &&
       last_error_right_after_call == ERROR_IO_PENDING)
      remember_overlapped_call_until_the_next_scanner_srb(
        seq, lpOutBuffer, nOutBufferSize, lpInBuffer);

    if(is_logged_code(dwIoControlCode) &&
       !(g_log_only_scanner_srbs &&
         g_records_logged >= FT_QUIET_RECORD_LIMIT)) {
      g_records_logged++;

      if(ret != 0 &&
         lpOutBuffer != NULL &&
         lpBytesReturned != NULL &&
         *lpBytesReturned > 0) {
        DWORD ob = *lpBytesReturned;
        out_head_len = ob < FT_HEAD_CAPTURE_BYTES ? ob : FT_HEAD_CAPTURE_BYTES;
        ft_copy(out_head, lpOutBuffer, out_head_len);
      }

      rlen = ft_fmt_ioctl_record(
        rec, sizeof rec, (unsigned long)(ULONG_PTR)hDevice,
        (unsigned long)GetCurrentProcessId(), seq,
        (unsigned long)GetTickCount(), (unsigned long)dwIoControlCode,
        (size_t)nInBufferSize, in_head, in_head_len, ret != 0,
        ret != 0 ? 0 : (unsigned long)last_error_right_after_call,
        (ret != 0 && lpBytesReturned != NULL) ? (size_t)*lpBytesReturned : 0,
        out_head, out_head_len);
      if(rlen > 0) write_trace_line_in_one_fwrite(rec, (size_t)rlen);
    }
  }

  g_is_inside_hook = 0;
  SetLastError(last_error_right_after_call);
  return ret;
}

static int write_jmp_rel32(void* target, const void* dst) {
  BYTE* t = (BYTE*)target;
  DWORD old_prot;
  DWORD jmp_off;

  if(!VirtualProtect(t, 5, PAGE_EXECUTE_READWRITE, &old_prot)) return 0;
  jmp_off = (DWORD)((BYTE*)dst - t - 5);
  t[0] = X86_JMP_REL32_OPCODE;
  ft_copy(t + 1, &jmp_off, 4);
  VirtualProtect(t, 5, old_prot, &old_prot);
  FlushInstructionCache(GetCurrentProcess(), t, 5);
  return 1;
}

static int is_win7_jmp_thunk_to_kernelbase(const BYTE* prologue) {
  return prologue[0] == X86_JMP_REL32_OPCODE;
}

static void rebase_jmp_rel32_moved_from_target_to_trampoline(const BYTE* target,
                                                             BYTE* trampoline) {
  LONG rel, rebased;
  ft_copy(&rel, trampoline + 1, 4);
  rebased = rel + (LONG)(target - trampoline);
  ft_copy(trampoline + 1, &rebased, 4);
}

static int is_stealable_prologue(const BYTE* p, const char** reason) {
  static const BYTE xp_hotpatch_prologue[5] = {0x8B, 0xFF, 0x55, 0x8B, 0xEC};
  int i;

  for(i = 0; i < 5; i++) {
    if(p[i] == X86_CALL_REL32_OPCODE) {
      *reason = "call_rel32_in_prologue";
      return 0;
    }
  }
  if(is_win7_jmp_thunk_to_kernelbase(p)) return 1;
  for(i = 0; i < 5; i++) {
    if(p[i] != xp_hotpatch_prologue[i]) {
      *reason = "unknown_prologue";
      return 0;
    }
  }
  return 1;
}

static int install_hook(void* target, void* replacement, void** original,
                        const char** reason) {
  BYTE* trampoline;
  DWORD jmp_back;

  if(!is_stealable_prologue((const BYTE*)target, reason)) return 0;

  trampoline = (BYTE*)VirtualAlloc(
    NULL, TRAMPOLINE_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
  if(!trampoline) {
    *reason = "VirtualAlloc_failed";
    return 0;
  }

  ft_copy(trampoline, target, STOLEN_PROLOGUE_BYTES);
  if(is_win7_jmp_thunk_to_kernelbase(trampoline))
    rebase_jmp_rel32_moved_from_target_to_trampoline((const BYTE*)target,
                                                     trampoline);
  trampoline[TRAMPOLINE_JMP_BACK_OPCODE_AT] = X86_JMP_REL32_OPCODE;
  jmp_back = (DWORD)((BYTE*)target +
                     STOLEN_PROLOGUE_BYTES -
                     trampoline -
                     TRAMPOLINE_JMP_BACK_OPCODE_AT -
                     X86_JMP_REL32_BYTES);
  ft_copy(trampoline + TRAMPOLINE_JMP_BACK_REL32_AT, &jmp_back, 4);

  *original = (void*)trampoline;

  if(!write_jmp_rel32(target, replacement)) {
    *reason = "VirtualProtect_failed";
    return 0;
  }
  return 1;
}

static void log_hook_loaded(const char* name, const char* prologue) {
  char line[200];
  int n;
  n = snprintf(line, sizeof line,
               "{\"tag\":\"hook_loaded\",\"target\":\"%s\","
               "\"status\":\"ok\",\"prologue\":\"%s\",\"pid\":%lu}",
               name, prologue, (unsigned long)GetCurrentProcessId());
  if(n > 0 && (size_t)n < sizeof line)
    write_trace_line_in_one_fwrite(line, (size_t)n);
}

static void log_install_failed(const char* name, const char* reason) {
  char line[200];
  int n;
  n = snprintf(line, sizeof line,
               "{\"tag\":\"install_failed\",\"target\":\"%s\","
               "\"reason\":\"%s\",\"pid\":%lu}",
               name, reason, (unsigned long)GetCurrentProcessId());
  if(n > 0 && (size_t)n < sizeof line)
    write_trace_line_in_one_fwrite(line, (size_t)n);
}

static void hook_kernel32_export(const char* name, void* replacement,
                                 void** original) {
  HMODULE k32 = GetModuleHandleA("kernel32.dll");
  void* target = k32 ? (void*)GetProcAddress(k32, name) : NULL;
  const char* fail_reason = "unknown";
  const char* prologue;

  if(!target) {
    log_install_failed(name, k32 ? "export_not_found" : "kernel32_not_found");
    return;
  }
  prologue = is_win7_jmp_thunk_to_kernelbase((const BYTE*)target)
               ? "e9_thunk"
               : "xp_hotpatch";
  if(install_hook(target, replacement, original, &fail_reason))
    log_hook_loaded(name, prologue);
  else
    log_install_failed(name, fail_reason);
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
  (void)reserved;
  if(reason == DLL_PROCESS_ATTACH) {
    char envbuf[8];
    DWORD envn = GetEnvironmentVariableA("FT_PASSTHRU", envbuf, sizeof envbuf);
    DWORD qn = GetEnvironmentVariableA("FT_QUIET", envbuf, sizeof envbuf);
    InitializeCriticalSection(&g_trace_write_lock);
    DisableThreadLibraryCalls(hinst);
    set_trace_paths_next_to_dll_or_cwd(hinst);
    g_log_file_kept_open_between_records = fopen(g_log_path, "a");
    g_payload_sidecar_file = fopen(g_payload_sidecar_path, "ab");
    g_passthru_without_logging = (envn > 0 && envn < sizeof envbuf);
    g_log_only_scanner_srbs = (qn > 0 && qn < sizeof envbuf);
    hook_kernel32_export("DeviceIoControl", (void*)hooked_DeviceIoControl,
                         (void**)&g_trampoline_to_original);
  } else if(reason == DLL_PROCESS_DETACH) {
    EnterCriticalSection(&g_trace_write_lock);
    if(g_log_file_kept_open_between_records) {
      fclose(g_log_file_kept_open_between_records);
      g_log_file_kept_open_between_records = NULL;
    }
    if(g_payload_sidecar_file) {
      fclose(g_payload_sidecar_file);
      g_payload_sidecar_file = NULL;
    }
    LeaveCriticalSection(&g_trace_write_lock);
    DeleteCriticalSection(&g_trace_write_lock);
  }
  return TRUE;
}
