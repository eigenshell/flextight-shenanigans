/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <string.h>
#include <windows.h>

#define LOADLIBRARY_WAIT_PAST_ANTIVIRUS_STALLS INFINITE

#ifdef _WIN64
#error "inject must be built 32-bit (FlexColor is a 32-bit app)"
#endif

static void ft_strcpy(char* dst, const char* src) {
  while((*dst++ = *src++) != '\0');
}

static size_t ft_strlen_(const char* s) {
  const char* p = s;
  while(*p) p++;
  return (size_t)(p - s);
}

int main(int argc, char** argv) {
  STARTUPINFOA si;
  PROCESS_INFORMATION pi;
  char own_exe_path[MAX_PATH];
  char hook_dll_path_next_to_exe[MAX_PATH + 16];
  char* slash;
  size_t directory_length_with_backslash, dll_path_bytes_with_nul;
  LPVOID remote;
  SIZE_T written;
  HANDLE hthread;
  DWORD wres, remote_dll_handle, exitcode;
  FARPROC loadlib;

  if(argc < 2) {
    fprintf(stderr, "usage: inject.exe <path\\to\\FlexColor.exe>\n");
    return 2;
  }

  memset(&si, 0, sizeof si);
  si.cb = sizeof si;
  memset(&pi, 0, sizeof pi);

  if(!CreateProcessA(argv[1], NULL, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL,
                     NULL, &si, &pi)) {
    fprintf(stderr, "inject: CreateProcessA failed (%lu)\n",
            (unsigned long)GetLastError());
    return 1;
  }

  if(!GetModuleFileNameA(NULL, own_exe_path, MAX_PATH)) {
    fprintf(stderr, "inject: GetModuleFileNameA failed (%lu)\n",
            (unsigned long)GetLastError());
    TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
  }
  slash = strrchr(own_exe_path, '\\');
  if(!slash) {
    fprintf(stderr, "inject: no backslash in own path\n");
    TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
  }
  directory_length_with_backslash = (size_t)(slash - own_exe_path) + 1;
  ft_strcpy(hook_dll_path_next_to_exe, own_exe_path);
  hook_dll_path_next_to_exe[directory_length_with_backslash] = '\0';
  ft_strcpy(hook_dll_path_next_to_exe + directory_length_with_backslash,
            "ft_hook.dll");
  dll_path_bytes_with_nul = ft_strlen_(hook_dll_path_next_to_exe) + 1;

  remote = VirtualAllocEx(pi.hProcess, NULL, dll_path_bytes_with_nul,
                          MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  if(!remote) {
    fprintf(stderr, "inject: VirtualAllocEx failed (%lu)\n",
            (unsigned long)GetLastError());
    TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
  }
  if(!WriteProcessMemory(pi.hProcess, remote, hook_dll_path_next_to_exe,
                         dll_path_bytes_with_nul, &written) ||
     written != dll_path_bytes_with_nul) {
    fprintf(stderr, "inject: WriteProcessMemory failed (%lu)\n",
            (unsigned long)GetLastError());
    TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
  }

  loadlib = GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA");
  if(!loadlib) {
    fprintf(stderr, "inject: GetProcAddress(LoadLibraryA) failed (%lu)\n",
            (unsigned long)GetLastError());
    TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
  }

  hthread =
    CreateRemoteThread(pi.hProcess, NULL, 0,
                       (LPTHREAD_START_ROUTINE)(void*)loadlib, remote, 0, NULL);
  if(!hthread) {
    fprintf(stderr, "inject: CreateRemoteThread failed (%lu)\n",
            (unsigned long)GetLastError());
    TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
  }

  wres = WaitForSingleObject(hthread, LOADLIBRARY_WAIT_PAST_ANTIVIRUS_STALLS);
  remote_dll_handle = 0;
  if(wres == WAIT_OBJECT_0) GetExitCodeThread(hthread, &remote_dll_handle);
  CloseHandle(hthread);

  if(wres != WAIT_OBJECT_0 || remote_dll_handle == 0) {
    fprintf(stderr, "inject: remote LoadLibrary failed (wait=%lu hmod=%lu)\n",
            (unsigned long)wres, (unsigned long)remote_dll_handle);
    TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
  }

  ResumeThread(pi.hThread);

  WaitForSingleObject(pi.hProcess, INFINITE);
  exitcode = 1;
  GetExitCodeProcess(pi.hProcess, &exitcode);

  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return (int)exitcode;
}
