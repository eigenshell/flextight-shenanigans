/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <tlhelp32.h>
#include <windows.h>

#define UIEV_LOG_NAME "flextrace_uiev.jsonl"
#define UIEV_TITLE_POLL_MS 250
#define UIEV_DRAG_MOVE_MIN_INTERVAL_MS 50
#define UIEV_GETTEXT_TIMEOUT_MS 100
#define UIEV_ANCESTORS_LOGGED 2
#define KEY_STATE_DOWN_BIT 0x8000

static FILE* g_log;
static char g_path[MAX_PATH];
static HHOOK g_hmouse, g_hkeyb;
static DWORD g_flexcolor_pid_or_zero;
static char g_last_logged_title[512];
static DWORD g_last_drag_move_tick_ms;

static void uiev_path_init(void) {
  char p[MAX_PATH];
  char* slash;
  size_t dirlen, j;

  if(GetModuleFileNameA(NULL, p, sizeof p) == 0) p[0] = '\0';
  slash = strrchr(p, '\\');
  if(!slash) {
    strcpy(g_path, UIEV_LOG_NAME);
    return;
  }
  dirlen = (size_t)(slash - p) + 1;
  for(j = 0; j < dirlen; j++) g_path[j] = p[j];
  for(j = 0; UIEV_LOG_NAME[j]; j++) g_path[dirlen + j] = UIEV_LOG_NAME[j];
  g_path[dirlen + j] = '\0';
}

static void write_json_string_escaped(const char* s) {
  fputc('"', g_log);
  for(; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if(c == '"' || c == '\\') {
      fputc('\\', g_log);
      fputc(c, g_log);
    } else if(c < 0x20) {
      fprintf(g_log, "\\u%04x", (unsigned)c);
    } else {
      fputc(c, g_log);
    }
  }
  fputc('"', g_log);
}

static void uiev_wtext(HWND hwnd, char* out, int cap) {
  DWORD_PTR res;

  out[0] = '\0';
  if(hwnd == NULL) return;
  if(SendMessageTimeoutA(hwnd, WM_GETTEXT, (WPARAM)cap, (LPARAM)out,
                         SMTO_ABORTIFHUNG, UIEV_GETTEXT_TIMEOUT_MS, &res) == 0)
    out[0] = '\0';
}

static void uiev_resolve_flexpid(void) {
  HANDLE snap;
  PROCESSENTRY32 pe;

  g_flexcolor_pid_or_zero = 0;
  snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if(snap == INVALID_HANDLE_VALUE) return;
  pe.dwSize = sizeof pe;
  if(Process32First(snap, &pe)) {
    do {
      char name[MAX_PATH];
      size_t i;
      for(i = 0; pe.szExeFile[i] && i < sizeof name - 1; i++)
        name[i] = (char)tolower((unsigned char)pe.szExeFile[i]);
      name[i] = '\0';
      if(strcmp(name, "flexcolor.exe") == 0) {
        g_flexcolor_pid_or_zero = pe.th32ProcessID;
        break;
      }
    } while(Process32Next(snap, &pe));
  }
  CloseHandle(snap);
}

static void uiev_log_mouse(const char* kind, int x, int y,
                           const char* button_or_null,
                           int wheel_direction_or_zero, DWORD t) {
  POINT pt;
  HWND w, fg, parent;
  char cls[128], wtxt[512], atxt[512], ftxt[512];
  RECT rc;
  int ctl, anc;

  pt.x = x;
  pt.y = y;
  w = WindowFromPoint(pt);
  fg = GetForegroundWindow();

  fprintf(g_log,
          "{\"tag\":\"uiev\",\"t\":%lu,\"kind\":\"%s\",\"x\":%d,\"y\":%d",
          (unsigned long)t, kind, x, y);
  if(button_or_null != NULL) fprintf(g_log, ",\"btn\":\"%s\"", button_or_null);
  if(wheel_direction_or_zero != 0)
    fprintf(g_log, ",\"wheel\":%d", wheel_direction_or_zero);

  if(w != NULL) {
    GetClassNameA(w, cls, sizeof cls);
    uiev_wtext(w, wtxt, sizeof wtxt);
    ctl = GetDlgCtrlID(w);
    GetWindowRect(w, &rc);
    fprintf(g_log, ",\"class\":");
    write_json_string_escaped(cls);
    fprintf(g_log, ",\"ctl\":%d,\"rect\":[%ld,%ld,%ld,%ld],\"wtext\":", ctl,
            (long)rc.left, (long)rc.top, (long)rc.right, (long)rc.bottom);
    write_json_string_escaped(wtxt);
    parent = GetParent(w);
    for(anc = 1; anc <= UIEV_ANCESTORS_LOGGED && parent != NULL; anc++) {
      uiev_wtext(parent, atxt, sizeof atxt);
      fprintf(g_log, ",\"anc%d\":", anc);
      write_json_string_escaped(atxt);
      parent = GetParent(parent);
    }
  }
  uiev_wtext(fg, ftxt, sizeof ftxt);
  fprintf(g_log, ",\"fg\":");
  write_json_string_escaped(ftxt);
  fputs("}\n", g_log);
  fflush(g_log);
}

static int is_any_mouse_button_held(void) {
  return (GetAsyncKeyState(VK_LBUTTON) & KEY_STATE_DOWN_BIT) ||
         (GetAsyncKeyState(VK_RBUTTON) & KEY_STATE_DOWN_BIT) ||
         (GetAsyncKeyState(VK_MBUTTON) & KEY_STATE_DOWN_BIT);
}

static LRESULT CALLBACK uiev_mouse_ll(int code, WPARAM wp, LPARAM lp) {
  if(code == HC_ACTION) {
    MSLLHOOKSTRUCT* m = (MSLLHOOKSTRUCT*)lp;
    DWORD t = GetTickCount();

    switch(wp) {
      case WM_LBUTTONDOWN:
        uiev_log_mouse("mdown", m->pt.x, m->pt.y, "l", 0, t);
        break;
      case WM_LBUTTONUP:
        uiev_log_mouse("mup", m->pt.x, m->pt.y, "l", 0, t);
        break;
      case WM_RBUTTONDOWN:
        uiev_log_mouse("mdown", m->pt.x, m->pt.y, "r", 0, t);
        break;
      case WM_RBUTTONUP:
        uiev_log_mouse("mup", m->pt.x, m->pt.y, "r", 0, t);
        break;
      case WM_MBUTTONDOWN:
        uiev_log_mouse("mdown", m->pt.x, m->pt.y, "m", 0, t);
        break;
      case WM_MBUTTONUP:
        uiev_log_mouse("mup", m->pt.x, m->pt.y, "m", 0, t);
        break;
      case WM_MOUSEWHEEL: {
        short delta = (short)HIWORD(m->mouseData);
        uiev_log_mouse("wheel", m->pt.x, m->pt.y, NULL, delta > 0 ? 1 : -1, t);
        break;
      }
      case WM_MOUSEMOVE:
        if(is_any_mouse_button_held()) {
          if(t - g_last_drag_move_tick_ms >= UIEV_DRAG_MOVE_MIN_INTERVAL_MS) {
            g_last_drag_move_tick_ms = t;
            uiev_log_mouse("move", m->pt.x, m->pt.y, NULL, 0, t);
          }
        }
        break;
      default:
        break;
    }
  }
  return CallNextHookEx(g_hmouse, code, wp, lp);
}

static LRESULT CALLBACK uiev_key_ll(int code, WPARAM wp, LPARAM lp) {
  if(code == HC_ACTION &&
     (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN) &&
     g_flexcolor_pid_or_zero != 0) {
    KBDLLHOOKSTRUCT* k = (KBDLLHOOKSTRUCT*)lp;
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    char ftxt[512];

    GetWindowThreadProcessId(fg, &pid);
    if(pid == g_flexcolor_pid_or_zero) {
      uiev_wtext(fg, ftxt, sizeof ftxt);
      fprintf(g_log,
              "{\"tag\":\"uiev\",\"t\":%lu,\"kind\":\"key\",\"vk\":%lu,\"fg\":",
              (unsigned long)GetTickCount(), (unsigned long)k->vkCode);
      write_json_string_escaped(ftxt);
      fputs("}\n", g_log);
      fflush(g_log);
    }
  }
  return CallNextHookEx(g_hkeyb, code, wp, lp);
}

static int is_tick_of_the_timer_without_window_proc(const MSG* message) {
  return message->message == WM_TIMER;
}

static void uiev_title_poll(void) {
  HWND fg;
  char ftxt[512];

  uiev_resolve_flexpid();
  fg = GetForegroundWindow();
  uiev_wtext(fg, ftxt, sizeof ftxt);
  if(strcmp(ftxt, g_last_logged_title) != 0) {
    fprintf(g_log, "{\"tag\":\"uiev\",\"t\":%lu,\"kind\":\"title\",\"fg\":",
            (unsigned long)GetTickCount());
    write_json_string_escaped(ftxt);
    fputs("}\n", g_log);
    fflush(g_log);
    strncpy(g_last_logged_title, ftxt, sizeof g_last_logged_title - 1);
    g_last_logged_title[sizeof g_last_logged_title - 1] = '\0';
  }
}

int main(void) {
  MSG msg;

  uiev_path_init();
  g_log = fopen(g_path, "ab");
  if(g_log == NULL) return 1;

  g_hmouse =
    SetWindowsHookEx(WH_MOUSE_LL, uiev_mouse_ll, GetModuleHandle(NULL), 0);
  g_hkeyb =
    SetWindowsHookEx(WH_KEYBOARD_LL, uiev_key_ll, GetModuleHandle(NULL), 0);
  if(g_hmouse == NULL || g_hkeyb == NULL) {
    fprintf(g_log,
            "{\"tag\":\"uiev_loaded\",\"status\":\"failed\",\"mouse\":%d,"
            "\"key\":%d}\n",
            g_hmouse != NULL, g_hkeyb != NULL);
    fflush(g_log);
    return 1;
  }
  fprintf(g_log, "{\"tag\":\"uiev_loaded\",\"status\":\"ok\",\"path\":");
  write_json_string_escaped(g_path);
  fputs("}\n", g_log);
  fflush(g_log);

  SetTimer(NULL, 1, UIEV_TITLE_POLL_MS, NULL);

  while(GetMessage(&msg, NULL, 0, 0) > 0) {
    if(is_tick_of_the_timer_without_window_proc(&msg))
      uiev_title_poll();
    else {
      TranslateMessage(&msg);
      DispatchMessage(&msg);
    }
  }
  return 0;
}
