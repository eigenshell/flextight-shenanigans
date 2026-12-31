/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ftweb.h"
#include "qx_cli_address.h"
#include "qx_cli_client.h"
#include "qx_cli_command.h"
#include "qx_cli_develop.h"
#include "qx_cli_dust_frames.h"
#include "qx_cli_engine.h"
#include "qx_cli_faulty.h"
#include "qx_cli_focusmap.h"
#include "qx_cli_library.h"
#include "qx_cli_log.h"
#include "qx_cli_look.h"
#include "qx_cli_microcode.h"
#include "qx_cli_print.h"
#include "qx_cli_render.h"
#include "qx_cli_scan.h"
#include "qx_cli_session.h"
#include "qx_cli_setup.h"
#include "qx_cli_sse.h"
#include "qx_cli_trust.h"
#include "qx_cli_untested.h"
#include "qx_cli_viewer.h"
#include "qx_cli_window.h"
#include "qx_json.h"

#define ADDRESS_OPTION "--sancho"
#define ADDRESS_VARIABLE "SANCHO_URL"
#define HTTP_OK 200
#define HTTP_NOT_FOUND 404
#define EVENT_STREAM_SILENT_AT_MOST_MS 60000
#define ENGINE_STALL_VARIABLE "QX_TEST_ENGINE_STALL_MS"
#define READER_STALL_VARIABLE "QX_TEST_READER_STALL_MS"
#define TASK_ID_DIGITS_MAX 9
#define PATH_BYTES 64
#define TASKS_A_QUEUE_HOLDS 32
#define UNKNOWN_ARGUMENT_TEXT_BYTES 256

typedef enum command {
  COMMAND_NONE,
  COMMAND_STATUS,
  COMMAND_WATCH,
  COMMAND_STOP,
  COMMAND_LIBRARY,
  COMMAND_SCAN,
  COMMAND_DEVELOP,
  COMMAND_LIST,
  COMMAND_RENDER,
  COMMAND_DELETE,
  COMMAND_PRINT,
  COMMAND_LOOK,
  COMMAND_DUST,
  COMMAND_FOCUSMAP,
  COMMAND_FAULTY,
  COMMAND_LOG,
  COMMAND_MICROCODE,
  COMMAND_SETUP,
  COMMAND_HELP
} command;

typedef struct options {
  command chosen;
  const char* url_or_null;
  const char* fingerprint_or_null;
  const char* task_id_or_null;
  const char* library_action_or_null;
  const char* library_folder_or_null;
  const char* holder_or_null;
  const char* emulsion_or_null;
  const char* ppi_or_null;
  const char* frames_or_null;
  const char* job_file_or_null;
  const char* spool_or_null;
  const char* scan_or_null;
  const char* frame_or_null;
  const char* clicks_or_null;
  const char* tone_or_null;
  const char* rotate_or_null;
  const char* name_or_null;
  const char* paper_or_null;
  const char* compare_or_null;
  const char* noise_reduction_or_null;
  const char* dust_or_null;
  const char* focusmap_action_or_null;
  const char* focusmap_file_or_null;
  const char* faulty_action_or_null;
  const char* faulty_file_or_null;
  const char* log_file_or_null;
  const char* window_or_null;
  const char* bin_or_null;
  const char* microcode_action_or_null;
  const char* microcode_file_or_null;
  const char* setup_action_or_null;
  const char* ssid_or_null;
  const char* password_file_or_null;
  bool is_plain_http_allowed;
  bool is_json;
  bool is_take_over;
  bool is_queued_only;
  bool is_preview_only;
  bool is_spool_kept;
  bool is_jpeg_skipped;
  bool is_fastest;
  bool is_most_dmax;
  bool is_probe_on;
  bool is_reset;
} options;

typedef struct watch_state {
  bool is_json;
} watch_state;

static volatile sig_atomic_t g_stop_requested;

static void note_stop_request(int signal_number) {
  (void)signal_number;
  qx_cli_ask_to_stop(&g_stop_requested);
}

static void catch_stop_signals(void) {
  struct sigaction on_stop;
  memset(&on_stop, 0, sizeof on_stop);
  on_stop.sa_handler = note_stop_request;
  sigemptyset(&on_stop.sa_mask);
  sigaction(SIGINT, &on_stop, NULL);
  sigaction(SIGTERM, &on_stop, NULL);
  struct sigaction ignore;
  memset(&ignore, 0, sizeof ignore);
  ignore.sa_handler = SIG_IGN;
  sigemptyset(&ignore.sa_mask);
  sigaction(SIGPIPE, &ignore, NULL);
}

static void print_usage(FILE* out) {
  fprintf(out,
          "usage: qx [options] status\n"
          "       qx [options] watch\n"
          "       qx [options] [--take-over] stop [ID | --queued]\n"
          "       qx library init DIR\n"
          "       qx [options] [--take-over] scan --emulsion E --ppi N "
          "[--holder H]\n"
          "              [--library DIR] [--preview-only | --frames LIST]\n"
          "              [--fastest | --most-dmax] [--probe-focus] "
          "[--job FILE]\n"
          "              [--keep-spool] [--no-jpeg] [--dust on]\n"
          "       qx [options] [--take-over] scan --window x,y,w,h --ppi N "
          "--holder H\n"
          "              [--bin B] [--keep-spool]\n"
          "       qx [options] [--take-over] focusmap get | put FILE\n"
          "       qx [options] [--take-over] faulty get | put FILE\n"
          "       qx [--library DIR] [--keep-spool] [--json] develop SPOOL "
          "[--faulty FILE]\n"
          "       qx log FILE\n"
          "       qx [--library DIR] [--json] ls\n"
          "       qx [--library DIR] [--json] render SCAN [--frame N]\n"
          "       qx [--library DIR] [--json] [options] rm SCAN\n"
          "       qx [--library DIR] [--json] print SCAN [--frame N] "
          "[--clicks c,m,y,d]\n"
          "              [--tone blacks,shadows,highlights,whites]\n"
          "              [--rotate 0|90|180|270] [--name T] [--emulsion E] "
          "[--paper P|own]\n"
          "       qx [--library DIR] [--json] look SCAN --frame N "
          "[--emulsion E] [--paper P|own]\n"
          "              [--tone blacks,shadows,highlights,whites]\n"
          "              [--clicks c,m,y,d] [--rotate 0|90|180|270] "
          "[--nr on|off] [--dust on|off]\n"
          "              [--reset] [--compare DIR]\n"
          "       qx [--library DIR] [--json] dust SCAN [--frame N]\n"
          "       qx [options] microcode status\n"
          "       qx [options] [--take-over] microcode send FILE\n"
          "       qx [" ADDRESS_OPTION
          " http://ADDRESS] [--json] setup wifi "
          "[--ssid S]\n"
          "              [--password-file F]\n"
          "\n"
          "  %s URL         the scanner, https://host[:port] (or %s)\n"
          "  --fingerprint SHA  trust only the certificate with this SHA-256\n"
          "  --no-tls           allow a plain http:// address\n"
          "  --json             one JSON event per line on stdout\n"
          "  --take-over        take control from the page in control "
          "(its job ends)\n"
          "\n",
          ADDRESS_OPTION, ADDRESS_VARIABLE);
  fprintf(out,
          "status   the scanner software's version\n"
          "watch    the queue, the session and the tasks' lines, as they "
          "come\n"
          "stop     stop task ID, the running task, or (--queued) drop the "
          "queued ones\n"
          "library init DIR  make DIR a library the page opens\n"
          "scan     a new scan in the library (--library or %s): the "
          "preview,\n"
          "         its frames, then each frame's raw/*.dng and out/*.jpg; "
          "--holder auto\n"
          "         by default; --frames 1-4,6 or all (the default); "
          "--preview-only stops\n"
          "         after the preview; --job FILE takes the job text "
          "--preview-only wrote;\n"
          "         --fastest bins on the sensor, --most-dmax (the default) "
          "does not;\n"
          "         --probe-focus takes focus crops before each window's "
          "first frame\n"
          "         (untested: see #258);\n"
          "         --dust on: dust removal on for each frame, its JPEG made "
          "from its DNG\n"
          "scan --window  one raw window, no preview and no library: x,y,w,h "
          "in um on\n"
          "         holder H (the API's window), at --ppi and --bin (0: "
          "the scan server\n"
          "         picks), focus offset 0; writes window-<date>-<time>.dng "
          "here; the\n"
          "         scan server refuses an unsafe window (untested: see "
          "#258)\n"
          "focusmap get    the scanner's focus map, as it holds it\n"
          "focusmap put FILE  merge FILE's focus map lines into the "
          "scanner's map\n"
          "         (untested: see #258)\n"
          "faulty get    the faulty CCD pixels the scan server repairs beside "
          "the\n"
          "         scanner's own\n"
          "faulty put FILE  store FILE in their place, for the next task on: "
          "a CCD pixel\n"
          "         a line, then its channels (\"2710 g\"; none: all three); "
          "an empty\n"
          "         FILE clears them; pixels are numbered as in the scanner's "
          "own\n"
          "         Faul Pixs table\n"
          "log FILE  a scan log (scan.log in a scan folder) as JSON lines, "
          "one a line;\n"
          "         a log cut off or malformed at its end is printed up to "
          "its last\n"
          "         whole line, then a line says how it ended\n"
          "develop  write a kept window spool's frames into its scan "
          "again;\n"
          "         --faulty FILE repairs FILE's CCD pixels in them too\n"
          "ls       the library's scans and frames, as the page's Library "
          "lists them\n"
          "render   the JPEG and thumb of each frame that has none (or of "
          "--frame N)\n"
          "rm       delete a scan's whole folder, all its previews (a scanner "
          "named by %s or %s "
          "is asked\n"
          "         first whether a task still scans it)\n"
          "print    change the print as the scan screen does, then render "
          "the frame\n"
          "         (--frame N) or every scanned frame again; --clicks, "
          "--tone,\n"
          "         --rotate and --name need --frame; --paper with --frame is "
          "that frame's\n"
          "         alone; a click is a third of 2.5 cc, -297 to 297; --tone "
          "moves the\n"
          "         tones, -100 to 100 each\n"
          "look     the frame's choices in the Library's editor; --emulsion, "
          "--paper,\n"
          "         --clicks, --tone, --rotate, --nr (noise reduction), "
          "--dust (dust\n"
          "         removal)\n"
          "         keep new ones (not rendered);\n"
          "         --reset sets clicks, tone, noise reduction and dust "
          "removal back, as the\n"
          "         editor's Reset does; --compare DIR writes\n"
          "         its look and the base look as DIR/current.ppm and "
          "DIR/base.ppm\n"
          "dust     dust removal on for frame N (or every scanned frame), "
          "kept, and each\n"
          "         JPEG made without it rendered again with it, on the GPU "
          "(wgpu-native)\n"
          "microcode status  the scanner's microcode, as the page's Settings "
          "show it\n"
          "microcode send FILE  check FILE (MICROCOD.3XX from FlexColor) as "
          "the page does,\n"
          "         hand it to the scan server and wait for the scanner to "
          "run it\n"
          "         (untested: see #258)\n"
          "setup wifi  on the scan server's own Wi-Fi (plain http, %s by "
          "default):\n"
          "         the networks it sees; --ssid S joins S (password from "
          "--password-file\n"
          "         or asked on the terminal), then says the scan server's "
          "address,\n"
          "         its certificate's SHA-256 for --fingerprint, and the "
          "page's link\n"
          "         (untested: see #258)\n"
          "\n"
          "exit: 0 done, 1 failed, 2 bad command line, 3 another is in "
          "control,\n"
          "      4 scanner unreachable or its certificate refused\n"
          "\n"
          "untested on a scanner: %s=probe-focus,window,microcode-send,\n"
          "      setup-wifi,focusmap-put (each named) runs them anyway\n",
          QX_CLI_LIBRARY_VARIABLE, ADDRESS_OPTION, ADDRESS_VARIABLE,
          QX_CLI_SETUP_ACCESS_POINT_URL, QX_CLI_UNTESTED_VARIABLE);
}

static qx_cli_exit refuse_command_line(const char* reason) {
  fprintf(stderr, "qx: %s\n", reason);
  print_usage(stderr);
  return QX_CLI_EXIT_BAD_COMMAND_LINE;
}

static command command_named(const char* name) {
  if(strcmp(name, "status") == 0) return COMMAND_STATUS;
  if(strcmp(name, "watch") == 0) return COMMAND_WATCH;
  if(strcmp(name, "stop") == 0) return COMMAND_STOP;
  if(strcmp(name, "library") == 0) return COMMAND_LIBRARY;
  if(strcmp(name, "scan") == 0) return COMMAND_SCAN;
  if(strcmp(name, "develop") == 0) return COMMAND_DEVELOP;
  if(strcmp(name, "ls") == 0) return COMMAND_LIST;
  if(strcmp(name, "render") == 0) return COMMAND_RENDER;
  if(strcmp(name, "rm") == 0) return COMMAND_DELETE;
  if(strcmp(name, "print") == 0) return COMMAND_PRINT;
  if(strcmp(name, "look") == 0) return COMMAND_LOOK;
  if(strcmp(name, "dust") == 0) return COMMAND_DUST;
  if(strcmp(name, "focusmap") == 0) return COMMAND_FOCUSMAP;
  if(strcmp(name, "faulty") == 0) return COMMAND_FAULTY;
  if(strcmp(name, "log") == 0) return COMMAND_LOG;
  if(strcmp(name, "microcode") == 0) return COMMAND_MICROCODE;
  if(strcmp(name, "setup") == 0) return COMMAND_SETUP;
  if(strcmp(name, "help") == 0) return COMMAND_HELP;
  return COMMAND_NONE;
}

static bool takes_option_value(int argc, char** argv, int* at, const char* name,
                               const char** value) {
  size_t name_length = strlen(name);
  const char* argument = argv[*at];
  if(strncmp(argument, name, name_length) != 0) return false;
  if(argument[name_length] == '=') {
    *value = argument + name_length + 1;
    return true;
  }
  if(argument[name_length] != '\0' || *at + 1 >= argc) return false;
  *at += 1;
  *value = argv[*at];
  return true;
}

static bool takes_flag(const char* argument, const char* name, bool* flag) {
  if(strcmp(argument, name) != 0) return false;
  *flag = true;
  return true;
}

static bool is_library_viewer_command(command chosen) {
  return chosen == COMMAND_LIST ||
         chosen == COMMAND_RENDER ||
         chosen == COMMAND_DELETE ||
         chosen == COMMAND_PRINT ||
         chosen == COMMAND_LOOK ||
         chosen == COMMAND_DUST;
}

static bool is_print_command(command chosen) {
  return chosen == COMMAND_PRINT || chosen == COMMAND_LOOK;
}

static bool takes_positional(const char* argument, options* chosen) {
  if(argument[0] == '-') return false;
  if(chosen->chosen == COMMAND_NONE) {
    chosen->chosen = command_named(argument);
    return chosen->chosen != COMMAND_NONE;
  }
  if(is_library_viewer_command(chosen->chosen) &&
     chosen->chosen != COMMAND_LIST &&
     chosen->scan_or_null == NULL) {
    chosen->scan_or_null = argument;
    return true;
  }
  if(chosen->chosen == COMMAND_STOP && chosen->task_id_or_null == NULL) {
    chosen->task_id_or_null = argument;
    return true;
  }
  if(chosen->chosen == COMMAND_FOCUSMAP &&
     chosen->focusmap_action_or_null == NULL) {
    chosen->focusmap_action_or_null = argument;
    return true;
  }
  if(chosen->chosen == COMMAND_FOCUSMAP &&
     chosen->focusmap_file_or_null == NULL) {
    chosen->focusmap_file_or_null = argument;
    return true;
  }
  if(chosen->chosen == COMMAND_FAULTY &&
     chosen->faulty_action_or_null == NULL) {
    chosen->faulty_action_or_null = argument;
    return true;
  }
  if(chosen->chosen == COMMAND_LOG && chosen->log_file_or_null == NULL) {
    chosen->log_file_or_null = argument;
    return true;
  }
  if(chosen->chosen == COMMAND_FAULTY && chosen->faulty_file_or_null == NULL) {
    chosen->faulty_file_or_null = argument;
    return true;
  }
  if(chosen->chosen == COMMAND_MICROCODE &&
     chosen->microcode_action_or_null == NULL) {
    chosen->microcode_action_or_null = argument;
    return true;
  }
  if(chosen->chosen == COMMAND_MICROCODE &&
     chosen->microcode_file_or_null == NULL) {
    chosen->microcode_file_or_null = argument;
    return true;
  }
  if(chosen->chosen == COMMAND_SETUP && chosen->setup_action_or_null == NULL) {
    chosen->setup_action_or_null = argument;
    return true;
  }
  if(chosen->chosen == COMMAND_DEVELOP && chosen->spool_or_null == NULL) {
    chosen->spool_or_null = argument;
    return true;
  }
  if(chosen->chosen == COMMAND_LIBRARY &&
     chosen->library_action_or_null == NULL) {
    chosen->library_action_or_null = argument;
    return true;
  }
  if(chosen->chosen == COMMAND_LIBRARY &&
     chosen->library_folder_or_null == NULL) {
    chosen->library_folder_or_null = argument;
    return true;
  }
  return false;
}

static bool is_ppi(const char* text) {
  char* end = NULL;
  double ppi = strtod(text, &end);
  return end != text && *end == '\0' && ppi > 0;
}

static bool has_frame_choices(const options* chosen) {
  return chosen->frames_or_null != NULL ||
         chosen->job_file_or_null != NULL ||
         chosen->is_fastest ||
         chosen->is_most_dmax ||
         chosen->is_probe_on;
}

static const char* develop_mistake_or_null(const options* chosen) {
  if(chosen->chosen != COMMAND_DEVELOP) return NULL;
  if(chosen->spool_or_null == NULL) return "develop needs a SPOOL";
  if(chosen->library_folder_or_null == NULL ||
     chosen->library_folder_or_null[0] == '\0') {
    return "develop needs a library: --library DIR or " QX_CLI_LIBRARY_VARIABLE;
  }
  return NULL;
}

static const char* window_mistake_or_null(const options* chosen) {
  if(chosen->window_or_null == NULL) return "--bin is for scan --window";
  if(chosen->is_preview_only ||
     chosen->is_jpeg_skipped ||
     has_frame_choices(chosen) ||
     chosen->emulsion_or_null != NULL) {
    return "scan --window scans one raw window: --preview-only, --frames, "
           "--job, --fastest, --most-dmax, --probe-focus, --no-jpeg "
           "and --emulsion are for a scan of frames";
  }
  if(chosen->holder_or_null == NULL ||
     strcmp(chosen->holder_or_null, "auto") == 0) {
    return "scan --window needs --holder H, the id of the holder it scans on";
  }
  static ft_err error;
  qx_cli_window_options window;
  if(qx_cli_window_read(chosen->window_or_null, chosen->ppi_or_null,
                        chosen->bin_or_null, &window, &error) != 0) {
    return error.message;
  }
  return NULL;
}

static const char* scan_mistake_or_null(const options* chosen) {
  if(chosen->chosen != COMMAND_SCAN) {
    if(chosen->is_preview_only ||
       chosen->is_jpeg_skipped ||
       has_frame_choices(chosen) ||
       chosen->holder_or_null != NULL ||
       (chosen->emulsion_or_null != NULL &&
        is_print_command(chosen->chosen) == false) ||
       chosen->ppi_or_null != NULL ||
       chosen->window_or_null != NULL ||
       chosen->bin_or_null != NULL) {
      return "--preview-only, --frames, --job, --fastest, --most-dmax, "
             "--probe-focus, --no-jpeg, --holder, --ppi, --window and --bin "
             "are for scan, --emulsion for scan, print and look";
    }
    if(chosen->is_spool_kept && chosen->chosen != COMMAND_DEVELOP) {
      return "--keep-spool is for scan and develop";
    }
    return develop_mistake_or_null(chosen);
  }
  if(chosen->window_or_null != NULL || chosen->bin_or_null != NULL) {
    return window_mistake_or_null(chosen);
  }
  if(chosen->is_preview_only && has_frame_choices(chosen)) {
    return "--preview-only scans no frames: --frames, --job, --fastest, "
           "--most-dmax and --probe-focus are for a whole scan";
  }
  if(chosen->is_fastest && chosen->is_most_dmax) {
    return "--fastest or --most-dmax, not both";
  }
  if(chosen->emulsion_or_null == NULL) return "scan needs --emulsion";
  if(chosen->ppi_or_null == NULL || is_ppi(chosen->ppi_or_null) == false) {
    return "scan needs --ppi, a number above 0";
  }
  if(chosen->library_folder_or_null == NULL ||
     chosen->library_folder_or_null[0] == '\0') {
    return "scan needs a library: --library DIR or " QX_CLI_LIBRARY_VARIABLE;
  }
  return NULL;
}

static const char* focusmap_mistake_or_null(const options* chosen) {
  if(chosen->chosen != COMMAND_FOCUSMAP) return NULL;
  const char* action = chosen->focusmap_action_or_null;
  bool is_get = action != NULL && strcmp(action, "get") == 0;
  bool is_put = action != NULL && strcmp(action, "put") == 0;
  if(is_get && chosen->focusmap_file_or_null == NULL) return NULL;
  if(is_put && chosen->focusmap_file_or_null != NULL) return NULL;
  return "focusmap get, or focusmap put FILE";
}

static const char* faulty_mistake_or_null(const options* chosen) {
  if(chosen->chosen == COMMAND_DEVELOP) return NULL;
  if(chosen->chosen != COMMAND_FAULTY) {
    return chosen->faulty_file_or_null != NULL ? "--faulty is for develop"
                                               : NULL;
  }
  const char* action = chosen->faulty_action_or_null;
  bool is_get = action != NULL && strcmp(action, "get") == 0;
  bool is_put = action != NULL && strcmp(action, "put") == 0;
  if(is_get && chosen->faulty_file_or_null == NULL) return NULL;
  if(is_put && chosen->faulty_file_or_null != NULL) return NULL;
  return "faulty get, or faulty put FILE";
}

static const char* microcode_mistake_or_null(const options* chosen) {
  if(chosen->chosen != COMMAND_MICROCODE) return NULL;
  const char* action = chosen->microcode_action_or_null;
  bool is_status = action != NULL && strcmp(action, "status") == 0;
  bool is_send = action != NULL && strcmp(action, "send") == 0;
  if(is_status && chosen->microcode_file_or_null == NULL) {
    if(chosen->is_take_over) {
      return "microcode status asks as a viewer: --take-over is for "
             "microcode send";
    }
    return NULL;
  }
  if(is_send && chosen->microcode_file_or_null != NULL) return NULL;
  return "microcode status, or microcode send FILE";
}

static const char* setup_mistake_or_null(const options* chosen) {
  if(chosen->chosen != COMMAND_SETUP) {
    if(chosen->ssid_or_null != NULL || chosen->password_file_or_null != NULL) {
      return "--ssid and --password-file are for setup wifi";
    }
    return NULL;
  }
  if(chosen->setup_action_or_null == NULL ||
     strcmp(chosen->setup_action_or_null, "wifi") != 0) {
    return "setup wifi";
  }
  if(chosen->password_file_or_null != NULL && chosen->ssid_or_null == NULL) {
    return "--password-file is for the network --ssid names";
  }
  if(chosen->ssid_or_null != NULL && chosen->ssid_or_null[0] == '\0') {
    return "--ssid: a network name";
  }
  if(chosen->is_take_over || chosen->is_queued_only) {
    return "--take-over and --queued are for the scanner's commands";
  }
  if(chosen->fingerprint_or_null != NULL || chosen->is_plain_http_allowed) {
    return "setup wifi speaks plain http to the scan server's own Wi-Fi: "
           "no --fingerprint or --no-tls";
  }
  return NULL;
}

static const char* library_mistake_or_null(const options* chosen) {
  if(chosen->chosen != COMMAND_LIBRARY) return NULL;
  if(chosen->library_action_or_null == NULL ||
     strcmp(chosen->library_action_or_null, "init") != 0 ||
     chosen->library_folder_or_null == NULL) {
    return "library init DIR";
  }
  return NULL;
}

static bool is_frame_number(const char* text) {
  char* end = NULL;
  long frame = strtol(text, &end, 10);
  return end != text && *end == '\0' && frame > 0 && frame <= INT32_MAX;
}

static bool is_on_or_off(const char* text) {
  return strcmp(text, "on") == 0 || strcmp(text, "off") == 0;
}

static const char* print_option_mistake_or_null(const options* chosen) {
  bool has_print_options = chosen->clicks_or_null != NULL ||
                           chosen->tone_or_null != NULL ||
                           chosen->rotate_or_null != NULL ||
                           chosen->paper_or_null != NULL;
  if(has_print_options && is_print_command(chosen->chosen) == false) {
    return "--clicks, --tone, --rotate and --paper are for print and look";
  }
  if(chosen->name_or_null != NULL && chosen->chosen != COMMAND_PRINT) {
    return "--name is for print";
  }
  bool has_look_options = chosen->compare_or_null != NULL ||
                          chosen->noise_reduction_or_null != NULL ||
                          chosen->dust_or_null != NULL ||
                          chosen->is_reset;
  if(has_look_options &&
     chosen->chosen != COMMAND_LOOK &&
     (chosen->chosen != COMMAND_SCAN ||
      chosen->compare_or_null != NULL ||
      chosen->noise_reduction_or_null != NULL ||
      chosen->is_reset)) {
    return "--compare, --nr and --reset are for look, --dust for scan and "
           "look";
  }
  if(chosen->noise_reduction_or_null != NULL &&
     is_on_or_off(chosen->noise_reduction_or_null) == false) {
    return "--nr: on or off";
  }
  if(chosen->dust_or_null != NULL &&
     is_on_or_off(chosen->dust_or_null) == false) {
    return "--dust: on or off";
  }
  bool needs_a_frame = chosen->chosen == COMMAND_LOOK ||
                       chosen->clicks_or_null != NULL ||
                       chosen->tone_or_null != NULL ||
                       chosen->rotate_or_null != NULL ||
                       chosen->name_or_null != NULL;
  if(needs_a_frame && chosen->frame_or_null == NULL) {
    return "look, --clicks, --tone, --rotate and --name need --frame N";
  }
  return NULL;
}

static const char* viewer_mistake_or_null(const options* chosen) {
  bool is_viewer = is_library_viewer_command(chosen->chosen);
  if(chosen->frame_or_null != NULL &&
     chosen->chosen != COMMAND_RENDER &&
     chosen->chosen != COMMAND_DUST &&
     is_print_command(chosen->chosen) == false) {
    return "--frame is for render, print, look and dust";
  }
  if(chosen->frame_or_null != NULL &&
     is_frame_number(chosen->frame_or_null) == false) {
    return "--frame: a frame number is a whole number from 1";
  }
  const char* mistake = print_option_mistake_or_null(chosen);
  if(mistake != NULL || is_viewer == false) return mistake;
  if(chosen->chosen != COMMAND_LIST && chosen->scan_or_null == NULL) {
    return "render, rm, print, look and dust need a SCAN (its name in "
           "scans/)";
  }
  if(chosen->library_folder_or_null == NULL ||
     chosen->library_folder_or_null[0] == '\0') {
    return "a library: --library DIR or " QX_CLI_LIBRARY_VARIABLE;
  }
  if(chosen->is_take_over || chosen->is_queued_only) {
    return "--take-over and --queued are for the scanner's commands";
  }
  return NULL;
}

static bool is_task_id(const char* text) {
  size_t digits = strlen(text);
  if(digits == 0 || digits > TASK_ID_DIGITS_MAX) return false;
  for(size_t index = 0; index < digits; index++) {
    if(text[index] < '0' || text[index] > '9') return false;
  }
  return strtoul(text, NULL, 10) > 0;
}

static const char* log_mistake_or_null(const options* chosen) {
  if(chosen->log_file_or_null == NULL) return "log needs a FILE";
  const char* const given[] = {
    chosen->fingerprint_or_null, chosen->library_folder_or_null,
    chosen->holder_or_null,      chosen->emulsion_or_null,
    chosen->ppi_or_null,         chosen->frames_or_null,
    chosen->job_file_or_null,    chosen->frame_or_null,
    chosen->clicks_or_null,      chosen->rotate_or_null,
    chosen->name_or_null,        chosen->paper_or_null,
    chosen->compare_or_null,     chosen->noise_reduction_or_null,
    chosen->dust_or_null,        chosen->faulty_file_or_null,
    chosen->window_or_null,      chosen->bin_or_null,
    chosen->ssid_or_null,        chosen->password_file_or_null};
  bool is_flag_given = chosen->is_plain_http_allowed ||
                       chosen->is_take_over ||
                       chosen->is_queued_only ||
                       chosen->is_preview_only ||
                       chosen->is_spool_kept ||
                       chosen->is_jpeg_skipped ||
                       chosen->is_fastest ||
                       chosen->is_most_dmax ||
                       chosen->is_probe_on ||
                       chosen->is_reset;
  for(size_t at = 0; at < sizeof given / sizeof *given; at++) {
    if(given[at] != NULL) is_flag_given = true;
  }
  return is_flag_given ? "log takes a FILE and no other option" : NULL;
}

static const char* command_line_mistake_or_null(const options* chosen) {
  if(chosen->chosen == COMMAND_NONE) return "no command";
  if(chosen->chosen == COMMAND_HELP) return NULL;
  if(chosen->chosen == COMMAND_LOG) return log_mistake_or_null(chosen);
  if(chosen->is_take_over &&
     chosen->chosen != COMMAND_STOP &&
     chosen->chosen != COMMAND_SCAN &&
     chosen->chosen != COMMAND_FOCUSMAP &&
     chosen->chosen != COMMAND_FAULTY &&
     chosen->chosen != COMMAND_MICROCODE) {
    return "--take-over is for commands that take control (stop, scan, "
           "focusmap, faulty, microcode send)";
  }
  const char* mistake = library_mistake_or_null(chosen);
  if(mistake == NULL) mistake = microcode_mistake_or_null(chosen);
  if(mistake == NULL) mistake = setup_mistake_or_null(chosen);
  if(mistake == NULL) mistake = focusmap_mistake_or_null(chosen);
  if(mistake == NULL) mistake = faulty_mistake_or_null(chosen);
  if(mistake == NULL) mistake = scan_mistake_or_null(chosen);
  if(mistake == NULL) mistake = viewer_mistake_or_null(chosen);
  if(mistake != NULL) return mistake;
  if(is_library_viewer_command(chosen->chosen)) return NULL;
  if(chosen->chosen == COMMAND_LIBRARY || chosen->chosen == COMMAND_DEVELOP) {
    if(chosen->is_take_over || chosen->is_queued_only) {
      return "--take-over and --queued are for the scanner's commands";
    }
    return NULL;
  }
  if(chosen->is_queued_only && chosen->chosen != COMMAND_STOP) {
    return "--queued is for stop";
  }
  if(chosen->is_queued_only && chosen->task_id_or_null != NULL) {
    return "stop takes an ID or --queued, not both";
  }
  if(chosen->task_id_or_null != NULL &&
     is_task_id(chosen->task_id_or_null) == false) {
    return "a task ID is a whole number from 1";
  }
  if(chosen->url_or_null == NULL || chosen->url_or_null[0] == '\0') {
    return "no scanner address: give " ADDRESS_OPTION
           " URL or set " ADDRESS_VARIABLE;
  }
  return NULL;
}

static bool read_command_line(int argc, char** argv, options* chosen,
                              const char** mistake) {
  memset(chosen, 0, sizeof *chosen);
  for(int at = 1; at < argc; at++) {
    const char* argument = argv[at];
    bool is_known =
      takes_option_value(argc, argv, &at, ADDRESS_OPTION,
                         &chosen->url_or_null) ||
      takes_option_value(argc, argv, &at, "--fingerprint",
                         &chosen->fingerprint_or_null) ||
      takes_flag(argument, "--no-tls", &chosen->is_plain_http_allowed) ||
      takes_flag(argument, "--json", &chosen->is_json) ||
      takes_flag(argument, "--take-over", &chosen->is_take_over) ||
      takes_flag(argument, "--queued", &chosen->is_queued_only) ||
      takes_option_value(argc, argv, &at, "--library",
                         &chosen->library_folder_or_null) ||
      takes_option_value(argc, argv, &at, "--holder",
                         &chosen->holder_or_null) ||
      takes_option_value(argc, argv, &at, "--emulsion",
                         &chosen->emulsion_or_null) ||
      takes_option_value(argc, argv, &at, "--ppi", &chosen->ppi_or_null) ||
      takes_option_value(argc, argv, &at, "--window",
                         &chosen->window_or_null) ||
      takes_option_value(argc, argv, &at, "--bin", &chosen->bin_or_null) ||
      takes_option_value(argc, argv, &at, "--faulty",
                         &chosen->faulty_file_or_null) ||
      takes_flag(argument, "--preview-only", &chosen->is_preview_only) ||
      takes_flag(argument, "--keep-spool", &chosen->is_spool_kept) ||
      takes_flag(argument, "--no-jpeg", &chosen->is_jpeg_skipped) ||
      takes_option_value(argc, argv, &at, "--frames",
                         &chosen->frames_or_null) ||
      takes_option_value(argc, argv, &at, "--job", &chosen->job_file_or_null) ||
      takes_flag(argument, "--fastest", &chosen->is_fastest) ||
      takes_flag(argument, "--most-dmax", &chosen->is_most_dmax) ||
      takes_flag(argument, "--probe-focus", &chosen->is_probe_on) ||
      takes_option_value(argc, argv, &at, "--frame", &chosen->frame_or_null) ||
      takes_option_value(argc, argv, &at, "--clicks",
                         &chosen->clicks_or_null) ||
      takes_option_value(argc, argv, &at, "--tone", &chosen->tone_or_null) ||
      takes_option_value(argc, argv, &at, "--rotate",
                         &chosen->rotate_or_null) ||
      takes_option_value(argc, argv, &at, "--name", &chosen->name_or_null) ||
      takes_option_value(argc, argv, &at, "--paper", &chosen->paper_or_null) ||
      takes_option_value(argc, argv, &at, "--compare",
                         &chosen->compare_or_null) ||
      takes_option_value(argc, argv, &at, "--nr",
                         &chosen->noise_reduction_or_null) ||
      takes_option_value(argc, argv, &at, "--dust", &chosen->dust_or_null) ||
      takes_flag(argument, "--reset", &chosen->is_reset) ||
      takes_option_value(argc, argv, &at, "--ssid", &chosen->ssid_or_null) ||
      takes_option_value(argc, argv, &at, "--password-file",
                         &chosen->password_file_or_null) ||
      takes_positional(argument, chosen);
    if(strcmp(argument, "--help") == 0 || strcmp(argument, "-h") == 0) {
      chosen->chosen = COMMAND_HELP;
      return true;
    }
    if(is_known == false) {
      static char unknown[UNKNOWN_ARGUMENT_TEXT_BYTES];
      snprintf(unknown, sizeof unknown, "%s: unknown argument", argument);
      *mistake = unknown;
      return false;
    }
  }
  if(chosen->url_or_null == NULL && chosen->chosen == COMMAND_SETUP) {
    chosen->url_or_null = QX_CLI_SETUP_ACCESS_POINT_URL;
  }
  if(chosen->url_or_null == NULL) {
    chosen->url_or_null = getenv(ADDRESS_VARIABLE);
  }
  bool needs_library = chosen->chosen == COMMAND_SCAN ||
                       chosen->chosen == COMMAND_DEVELOP ||
                       is_library_viewer_command(chosen->chosen);
  if(needs_library && chosen->library_folder_or_null == NULL) {
    chosen->library_folder_or_null = getenv(QX_CLI_LIBRARY_VARIABLE);
  }
  *mistake = command_line_mistake_or_null(chosen);
  return *mistake == NULL;
}

static bool is_action(const char* action_or_null, const char* action) {
  return action_or_null != NULL && strcmp(action_or_null, action) == 0;
}

static bool may_run_the_untested_features_it_asks_for(const options* chosen) {
  struct {
    bool is_asked;
    const char* feature;
  } asked[] = {
    {chosen->is_probe_on, "probe-focus"},
    {chosen->window_or_null != NULL, "window"},
    {chosen->chosen == COMMAND_MICROCODE &&
       is_action(chosen->microcode_action_or_null, "send"),
     "microcode-send"},
    {chosen->chosen == COMMAND_SETUP, "setup-wifi"},
    {chosen->chosen == COMMAND_FOCUSMAP &&
       is_action(chosen->focusmap_action_or_null, "put"),
     "focusmap-put"},
  };
  for(size_t at = 0; at < sizeof asked / sizeof asked[0]; at++) {
    if(asked[at].is_asked &&
       qx_cli_untested_may_run(asked[at].feature) == false) {
      return false;
    }
  }
  return true;
}

static void print_notice(void* context, const char* notice) {
  (void)context;
  fprintf(stderr, "qx: %s\n", notice);
}

static const char* address_mistake_or_null(const qx_cli_address* address,
                                           const options* chosen) {
  if(chosen->chosen == COMMAND_SETUP) {
    if(address->is_tls) {
      return "setup wifi speaks plain http to the scan server's own Wi-Fi: "
             "an http:// address";
    }
    return NULL;
  }
  if(address->is_tls && chosen->is_plain_http_allowed) {
    return "--no-tls is for an http:// address only";
  }
  if(address->is_tls == false && chosen->is_plain_http_allowed == false) {
    return "an http:// address is plain text: pass --no-tls to allow it";
  }
  if(address->is_tls == false && chosen->fingerprint_or_null != NULL) {
    return "--fingerprint is for an https:// address";
  }
  return NULL;
}

static qx_cli_exit set_up_client(const options* chosen, qx_cli_client* client) {
  memset(client, 0, sizeof *client);
  ft_err error = {""};
  if(qx_cli_address_parse(chosen->url_or_null, &client->address, &error) != 0) {
    return refuse_command_line(error.message);
  }
  const char* mistake = address_mistake_or_null(&client->address, chosen);
  if(mistake != NULL) return refuse_command_line(mistake);
  if(chosen->fingerprint_or_null != NULL &&
     qx_cli_trust_read_fingerprint(chosen->fingerprint_or_null,
                                   client->pinned_or_empty, &error) != 0) {
    return refuse_command_line(error.message);
  }
  if(client->address.is_tls &&
     qx_cli_trust_file_path(client->trust_path, &error) != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  client->stop_or_null = &g_stop_requested;
  client->on_notice = print_notice;
  return QX_CLI_EXIT_OK;
}

static qx_cli_exit show_status(qx_cli_client* client, bool is_json) {
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_request(client, "GET", "/api/status", "", &reply, &error);
  if(exchange != QX_CLI_EXCHANGED)
    return qx_cli_exit_for_exchange(exchange, &error);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  qx_json* status = qx_json_parse(reply.body, reply.body_length, NULL);
  if(reply.status_code != HTTP_OK || qx_json_is_object(status) == false) {
    result = qx_cli_say_unexpected_reply("GET /api/status", &reply);
  } else if(is_json) {
    qx_cli_json_field version = {"version", QX_CLI_FIELD_JSON, NULL, 0,
                                 qx_json_get(status, "version")};
    qx_cli_print_json_line("status", &version, version.value != NULL ? 1 : 0);
  } else {
    printf("version %s\n", qx_cli_text_member_or_empty(status, "version"));
    fflush(stdout);
  }
  qx_json_free(status);
  qx_cli_reply_free(&reply);
  return result;
}

static void print_task_words(const qx_json* task, bool is_first) {
  const char* reason = qx_cli_text_member_or_empty(task, "reason");
  printf("%s#%.0f %s %s %s%s%s%s", is_first ? " " : ", ",
         qx_cli_number_member_or_zero(task, "id"),
         qx_cli_text_member_or_empty(task, "kind"),
         qx_cli_text_member_or_empty(task, "name"),
         qx_cli_text_member_or_empty(task, "state"),
         reason[0] != '\0' ? " (" : "", reason, reason[0] != '\0' ? ")" : "");
}

static void print_queue_words(const qx_json* queue) {
  const qx_json* tasks = qx_json_get(queue, "tasks");
  printf("queue:");
  bool is_first = true;
  if(tasks != NULL && tasks->type == QX_JSON_ARRAY) {
    for(const qx_json* task = tasks->first; task != NULL; task = task->next) {
      print_task_words(task, is_first);
      is_first = false;
    }
  }
  if(is_first) printf(" empty");
  const qx_json* is_park_failed = qx_json_get(queue, "is_park_failed");
  if(is_park_failed != NULL &&
     is_park_failed->type == QX_JSON_BOOL &&
     is_park_failed->is_true) {
    printf("; the scanner did not park");
  }
  printf("\n");
}

static void print_session_words(const qx_json* session) {
  const qx_json* has_controller = qx_json_get(session, "has_controller");
  bool is_controlled = has_controller != NULL &&
                       has_controller->type == QX_JSON_BOOL &&
                       has_controller->is_true;
  printf("session: %s, epoch %.0f\n",
         is_controlled ? "in control" : "no one in control",
         qx_cli_number_member_or_zero(session, "epoch"));
}

static void print_event_words(const qx_cli_sse_event* event,
                              const qx_json* data_or_null) {
  if(strcmp(event->name, "queue") == 0 && data_or_null != NULL) {
    print_queue_words(data_or_null);
  } else if(strcmp(event->name, "session") == 0 && data_or_null != NULL) {
    print_session_words(data_or_null);
  } else if(strcmp(event->name, "line") == 0 && data_or_null != NULL) {
    printf("#%.0f %s\n", qx_cli_number_member_or_zero(data_or_null, "id"),
           qx_cli_text_member_or_empty(data_or_null, "text"));
  } else {
    printf("%s: %s\n", event->name, event->data);
  }
  fflush(stdout);
}

static void print_event_json(const qx_cli_sse_event* event,
                             const qx_json* data_or_null) {
  char* end = NULL;
  double id = strtod(event->id, &end);
  bool is_numbered = event->id[0] != '\0' && end != NULL && *end == '\0';
  qx_cli_json_field fields[2];
  size_t count = 0;
  if(is_numbered) {
    fields[count++] =
      (qx_cli_json_field){"id", QX_CLI_FIELD_NUMBER, NULL, id, NULL};
  }
  if(data_or_null != NULL) {
    fields[count++] =
      (qx_cli_json_field){"data", QX_CLI_FIELD_JSON, NULL, 0, data_or_null};
  } else {
    fields[count++] =
      (qx_cli_json_field){"data", QX_CLI_FIELD_TEXT, event->data, 0, NULL};
  }
  qx_cli_print_json_line(event->name, fields, count);
}

static int32_t show_event(void* context, const qx_cli_sse_event* event,
                          ft_err* error) {
  (void)error;
  const watch_state* state = context;
  qx_json* data = qx_json_parse(event->data, event->data_length, NULL);
  if(state->is_json) {
    print_event_json(event, data);
  } else {
    print_event_words(event, data);
  }
  qx_json_free(data);
  return 0;
}

static int32_t feed_event_reader(void* context, const uint8_t* bytes,
                                 size_t length, ft_err* error) {
  return qx_cli_sse_reader_feed(context, bytes, length, error);
}

static qx_cli_exit watch_tasks(qx_cli_client* client, bool is_json) {
  ft_err error = {""};
  watch_state state = {is_json};
  qx_cli_sse_reader events;
  qx_cli_sse_reader_begin(&events, show_event, &state);
  qx_cli_exchange exchange = qx_cli_client_stream(
    client, "/api/tasks/events", EVENT_STREAM_SILENT_AT_MOST_MS,
    feed_event_reader, &events, &error);
  qx_cli_sse_reader_end(&events);
  if(exchange == QX_CLI_STOPPED) return QX_CLI_EXIT_OK;
  if(exchange == QX_CLI_EXCHANGED) exchange = QX_CLI_UNREACHABLE;
  return qx_cli_exit_for_exchange(exchange, &error);
}

static bool is_task_live(const qx_json* task) {
  const char* state = qx_cli_text_member_or_empty(task, "state");
  return strcmp(state, "running") == 0 || strcmp(state, "waiting") == 0;
}

static qx_cli_exit find_live_tasks(qx_cli_client* client,
                                   uint32_t ids[TASKS_A_QUEUE_HOLDS],
                                   uint32_t* count) {
  *count = 0;
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_request(client, "GET", "/api/tasks", "", &reply, &error);
  if(exchange != QX_CLI_EXCHANGED)
    return qx_cli_exit_for_exchange(exchange, &error);
  qx_json* queue = qx_json_parse(reply.body, reply.body_length, NULL);
  const qx_json* tasks = qx_json_get(queue, "tasks");
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(reply.status_code != HTTP_OK ||
     tasks == NULL ||
     tasks->type != QX_JSON_ARRAY) {
    result = qx_cli_say_unexpected_reply("GET /api/tasks", &reply);
  } else {
    for(const qx_json* task = tasks->first;
        task != NULL && *count < TASKS_A_QUEUE_HOLDS; task = task->next) {
      if(is_task_live(task)) {
        ids[(*count)++] = (uint32_t)qx_cli_number_member_or_zero(task, "id");
      }
    }
  }
  qx_json_free(queue);
  qx_cli_reply_free(&reply);
  return result;
}

static qx_cli_exit stop_one_task(qx_cli_client* client,
                                 const qx_cli_session* session, uint32_t id,
                                 bool is_json) {
  char path[PATH_BYTES];
  snprintf(path, sizeof path, "/api/tasks/%u", (unsigned)id);
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange = qx_cli_client_request(
    client, "DELETE", path, session->token, &reply, &error);
  if(exchange != QX_CLI_EXCHANGED)
    return qx_cli_exit_for_exchange(exchange, &error);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  qx_json* answer = qx_json_parse(reply.body, reply.body_length, NULL);
  const char* was = qx_cli_text_member_or_empty(answer, "was");
  if(reply.status_code == HTTP_NOT_FOUND) {
    fprintf(stderr, "qx: no task %u\n", (unsigned)id);
    result = QX_CLI_EXIT_FAILED;
  } else if(reply.status_code != HTTP_OK) {
    result = qx_cli_say_unexpected_reply("DELETE /api/tasks", &reply);
  } else if(is_json) {
    qx_cli_json_field fields[] = {{"id", QX_CLI_FIELD_NUMBER, NULL, id, NULL},
                                  {"was", QX_CLI_FIELD_TEXT, was, 0, NULL}};
    qx_cli_print_json_line("stop", fields, sizeof fields / sizeof fields[0]);
  } else {
    printf("task %u: %s\n", (unsigned)id, was);
    fflush(stdout);
  }
  qx_json_free(answer);
  qx_cli_reply_free(&reply);
  return result;
}

static qx_cli_exit drop_queued_tasks(qx_cli_client* client,
                                     const qx_cli_session* session,
                                     bool is_json) {
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_request(client, "DELETE", "/api/tasks?state=queued",
                          session->token, &reply, &error);
  if(exchange != QX_CLI_EXCHANGED)
    return qx_cli_exit_for_exchange(exchange, &error);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  qx_json* answer = qx_json_parse(reply.body, reply.body_length, NULL);
  double dropped = qx_cli_number_member_or_zero(answer, "dropped");
  if(reply.status_code != HTTP_OK) {
    result =
      qx_cli_say_unexpected_reply("DELETE /api/tasks?state=queued", &reply);
  } else if(is_json) {
    qx_cli_json_field count = {"count", QX_CLI_FIELD_NUMBER, NULL, dropped,
                               NULL};
    qx_cli_print_json_line("dropped", &count, 1);
  } else {
    printf("dropped %.0f queued task%s\n", dropped, dropped == 1 ? "" : "s");
    fflush(stdout);
  }
  qx_json_free(answer);
  qx_cli_reply_free(&reply);
  return result;
}

static qx_cli_exit stop_tasks_in_control(qx_cli_client* client,
                                         const qx_cli_session* session,
                                         const options* chosen,
                                         const uint32_t* live_ids,
                                         uint32_t live_count) {
  if(chosen->is_queued_only) {
    return drop_queued_tasks(client, session, chosen->is_json);
  }
  if(chosen->task_id_or_null != NULL) {
    uint32_t id = (uint32_t)strtoul(chosen->task_id_or_null, NULL, 10);
    return stop_one_task(client, session, id, chosen->is_json);
  }
  if(live_count == 0) fprintf(stderr, "qx: no task running\n");
  qx_cli_exit result = QX_CLI_EXIT_OK;
  for(uint32_t index = 0; index < live_count && result == QX_CLI_EXIT_OK;
      index++) {
    result = stop_one_task(client, session, live_ids[index], chosen->is_json);
  }
  return result;
}

static qx_cli_exit stop_tasks(qx_cli_client* client, const options* chosen) {
  uint32_t live_ids[TASKS_A_QUEUE_HOLDS];
  uint32_t live_count = 0;
  bool is_running_ones =
    chosen->is_queued_only == false && chosen->task_id_or_null == NULL;
  if(is_running_ones) {
    qx_cli_exit found = find_live_tasks(client, live_ids, &live_count);
    if(found != QX_CLI_EXIT_OK) return found;
  }
  qx_cli_session session;
  qx_cli_exit claimed =
    qx_cli_claim_control(client, chosen->is_take_over, &session);
  if(claimed != QX_CLI_EXIT_OK) return claimed;
  qx_cli_exit result = QX_CLI_EXIT_FAILED;
  if(qx_cli_is_stop_asked(&g_stop_requested) == false) {
    result =
      stop_tasks_in_control(client, &session, chosen, live_ids, live_count);
  } else {
    fprintf(stderr, "qx: stopped\n");
  }
  qx_cli_release_control(client, &session);
  return result;
}

static qx_cli_exit init_library(const options* chosen) {
  ftw* engine = ftw_new();
  if(engine == NULL) {
    fprintf(stderr, "qx: out of memory for the engine\n");
    return QX_CLI_EXIT_FAILED;
  }
  ft_err error = {""};
  int32_t result =
    qx_cli_library_init(chosen->library_folder_or_null, engine, &error);
  ftw_free(engine);
  if(result != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  if(chosen->is_json) {
    qx_cli_json_field folder = {"folder", QX_CLI_FIELD_TEXT,
                                chosen->library_folder_or_null, 0, NULL};
    qx_cli_print_json_line("library", &folder, 1);
  }
  fprintf(stderr, "qx: %s is a library\n", chosen->library_folder_or_null);
  return QX_CLI_EXIT_OK;
}

static uint32_t milliseconds_from_the_environment(const char* name) {
  const char* text = getenv(name);
  if(text == NULL) return 0;
  return (uint32_t)strtoul(text, NULL, 10);
}

static qx_cli_exit develop(const options* chosen) {
  qx_cli_develop_options develop_options = {
    chosen->spool_or_null, chosen->library_folder_or_null,
    chosen->faulty_file_or_null, chosen->is_spool_kept, chosen->is_json};
  return qx_cli_develop(&develop_options);
}

static qx_cli_exit scan_a_window(qx_cli_client* client, const options* chosen) {
  qx_cli_window_options window;
  memset(&window, 0, sizeof window);
  ft_err error = {""};
  if(qx_cli_window_read(chosen->window_or_null, chosen->ppi_or_null,
                        chosen->bin_or_null, &window, &error) != 0) {
    return refuse_command_line(error.message);
  }
  window.holder = chosen->holder_or_null;
  window.is_spool_kept = chosen->is_spool_kept;
  window.is_json = chosen->is_json;
  window.is_take_over = chosen->is_take_over;
  window.stop = &g_stop_requested;
  return qx_cli_window(client, &window);
}

static qx_cli_exit scan(qx_cli_client* client, const options* chosen) {
  if(chosen->window_or_null != NULL) return scan_a_window(client, chosen);
  qx_cli_scan_options scan = {
    chosen->library_folder_or_null,
    chosen->holder_or_null != NULL ? chosen->holder_or_null : "auto",
    chosen->emulsion_or_null,
    strtod(chosen->ppi_or_null, NULL),
    chosen->is_preview_only,
    chosen->frames_or_null,
    chosen->job_file_or_null,
    chosen->is_fastest,
    chosen->is_probe_on,
    chosen->dust_or_null != NULL && strcmp(chosen->dust_or_null, "on") == 0,
    chosen->is_jpeg_skipped == false,
    chosen->is_spool_kept,
    chosen->is_json,
    chosen->is_take_over,
    milliseconds_from_the_environment(ENGINE_STALL_VARIABLE),
    milliseconds_from_the_environment(READER_STALL_VARIABLE),
    &g_stop_requested};
  return qx_cli_scan(client, &scan);
}

static int32_t read_print_settings(const options* chosen,
                                   qx_cli_print_settings* settings,
                                   ft_err* error) {
  memset(settings, 0, sizeof *settings);
  settings->emulsion_or_null = chosen->emulsion_or_null;
  settings->paper_or_null = chosen->paper_or_null;
  settings->name_or_null = chosen->name_or_null;
  settings->has_clicks = chosen->clicks_or_null != NULL;
  settings->has_tone = chosen->tone_or_null != NULL;
  settings->has_rotate = chosen->rotate_or_null != NULL;
  if(settings->has_clicks &&
     qx_cli_print_read_clicks(chosen->clicks_or_null, settings->cmyd_clicks,
                              error) != 0) {
    return -1;
  }
  if(settings->has_tone &&
     qx_cli_print_read_tone(chosen->tone_or_null, settings->tone, error) != 0) {
    return -1;
  }
  if(settings->has_rotate &&
     qx_cli_print_read_whole_number(chosen->rotate_or_null, "--rotate",
                                    &settings->clockwise_degrees, error) != 0) {
    return -1;
  }
  return 0;
}

static int32_t chosen_frame_or_0(const options* chosen) {
  if(chosen->frame_or_null == NULL) return 0;
  return (int32_t)strtol(chosen->frame_or_null, NULL, 10);
}

static qx_cli_exit print_again(const options* chosen) {
  qx_cli_print_options print = {chosen->library_folder_or_null,
                                chosen->scan_or_null,
                                chosen_frame_or_0(chosen),
                                {0},
                                chosen->is_json};
  ft_err error = {""};
  if(read_print_settings(chosen, &print.settings, &error) != 0) {
    return refuse_command_line(error.message);
  }
  return qx_cli_print(&print);
}

static qx_cli_exit look_at_a_frame(const options* chosen) {
  qx_cli_look_options look = {chosen->library_folder_or_null,
                              chosen->scan_or_null,
                              chosen_frame_or_0(chosen),
                              {0},
                              chosen->noise_reduction_or_null,
                              chosen->dust_or_null,
                              chosen->is_reset,
                              chosen->compare_or_null,
                              chosen->is_json};
  ft_err error = {""};
  if(read_print_settings(chosen, &look.settings, &error) != 0) {
    return refuse_command_line(error.message);
  }
  return qx_cli_look(&look);
}

typedef struct delete_facts {
  const char** strips_of_the_folder;
  uint32_t strip_count;
  const qx_json* tasks;
} delete_facts;

static int32_t write_delete_facts(const void* context, ft_text_buffer* out,
                                  ft_err* error) {
  static const char* const TASK_WORDS_SAID_EMPTY_WHEN_MISSING[] = {"kind",
                                                                   "state"};
  const delete_facts* facts = context;
  ft_append_text(out, "{\"strips\":[");
  for(uint32_t index = 0; index < facts->strip_count; index++) {
    if(index > 0) ft_append_text(out, ",");
    qx_json_write_string(facts->strips_of_the_folder[index], out);
  }
  ft_append_text(out, "],\"tasks\":");
  if(qx_cli_engine_write_missing_texts_as_empty(
       facts->tasks, TASK_WORDS_SAID_EMPTY_WHEN_MISSING,
       sizeof TASK_WORDS_SAID_EMPTY_WHEN_MISSING /
         sizeof TASK_WORDS_SAID_EMPTY_WHEN_MISSING[0],
       out, error) != 0) {
    return -1;
  }
  ft_append_text(out, "}");
  return 0;
}

static int32_t find_strips_of_the_folder(ftw* engine, const char* library,
                                         const char* folder,
                                         delete_facts* facts, ft_err* error) {
  for(const qx_json* task = facts->tasks->first; task != NULL;
      task = task->next) {
    const qx_json* strip = qx_json_get(task, "strip");
    if(strip == NULL || strip->type != QX_JSON_STRING) continue;
    qx_cli_place place;
    if(qx_cli_library_place(engine, library, strip->string, &place, error) !=
       0) {
      return -1;
    }
    if(strcmp(place.folder, folder) == 0) {
      facts->strips_of_the_folder[facts->strip_count++] = strip->string;
    }
  }
  return 0;
}

static qx_json* ask_delete_refusal(ftw* engine, const char* library,
                                   const char* folder, const qx_json* tasks,
                                   ft_err* error) {
  const char** strips = calloc(tasks->count + 1, sizeof *strips);
  if(strips == NULL) {
    ft_fail(error, "out of memory");
    return NULL;
  }
  delete_facts facts = {strips, 0, tasks};
  qx_json* refusal = NULL;
  if(find_strips_of_the_folder(engine, library, folder, &facts, error) == 0) {
    refusal = qx_cli_engine_queue(engine, "deleteRefusal", write_delete_facts,
                                  &facts, error);
  }
  free(strips);
  return refusal;
}

static qx_cli_exit refuse_while_a_task_scans(const char* library,
                                             const char* folder,
                                             const qx_json* tasks) {
  ftw* engine = ftw_new();
  if(engine == NULL) {
    fprintf(stderr, "qx: out of memory for the engine\n");
    return QX_CLI_EXIT_FAILED;
  }
  ft_err error = {""};
  qx_json* refusal = ask_delete_refusal(engine, library, folder, tasks, &error);
  ftw_free(engine);
  const char* why = qx_cli_text_member_or_empty(refusal, "why");
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(refusal == NULL) {
    fprintf(stderr, "qx: delete %s: %s\n", folder, error.message);
    result = QX_CLI_EXIT_FAILED;
  } else if(why[0] != '\0') {
    fprintf(stderr, "qx: delete %s: %s\n", folder, why);
    result = QX_CLI_EXIT_FAILED;
  }
  qx_json_free(refusal);
  return result;
}

static qx_cli_exit check_no_task_scans(qx_cli_client* client,
                                       const char* library,
                                       const char* folder) {
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_request(client, "GET", "/api/tasks", "", &reply, &error);
  if(exchange != QX_CLI_EXCHANGED)
    return qx_cli_exit_for_exchange(exchange, &error);
  qx_json* queue = qx_json_parse(reply.body, reply.body_length, NULL);
  const qx_json* tasks = qx_json_get(queue, "tasks");
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(reply.status_code != HTTP_OK ||
     tasks == NULL ||
     tasks->type != QX_JSON_ARRAY) {
    result = qx_cli_say_unexpected_reply("GET /api/tasks", &reply);
  }
  if(result == QX_CLI_EXIT_OK)
    result = refuse_while_a_task_scans(library, folder, tasks);
  qx_json_free(queue);
  qx_cli_reply_free(&reply);
  return result;
}

static qx_cli_exit delete_a_scan(const options* chosen) {
  bool is_scanner_named =
    chosen->url_or_null != NULL && chosen->url_or_null[0] != '\0';
  if(is_scanner_named) {
    catch_stop_signals();
    qx_cli_client client;
    qx_cli_exit set_up = set_up_client(chosen, &client);
    if(set_up != QX_CLI_EXIT_OK) return set_up;
    qx_cli_exit checked = check_no_task_scans(
      &client, chosen->library_folder_or_null, chosen->scan_or_null);
    qx_cli_client_close(&client);
    if(checked != QX_CLI_EXIT_OK) return checked;
  } else {
    fprintf(stderr,
            "qx: no scanner named (%s or %s): not asked whether a "
            "task still scans %s\n",
            ADDRESS_OPTION, ADDRESS_VARIABLE, chosen->scan_or_null);
  }
  return qx_cli_viewer_delete(chosen->library_folder_or_null,
                              chosen->scan_or_null, chosen->is_json);
}

static qx_cli_exit run_library_viewer_command(const options* chosen) {
  qx_cli_render_options render = {chosen->library_folder_or_null,
                                  chosen->scan_or_null,
                                  chosen_frame_or_0(chosen), chosen->is_json};
  switch(chosen->chosen) {
    case COMMAND_LIST:
      return qx_cli_viewer_list(chosen->library_folder_or_null,
                                chosen->is_json);
    case COMMAND_RENDER:
      return qx_cli_render(&render);
    case COMMAND_DELETE:
      return delete_a_scan(chosen);
    case COMMAND_PRINT:
      return print_again(chosen);
    case COMMAND_LOOK:
      return look_at_a_frame(chosen);
    case COMMAND_DUST:
      return qx_cli_dust_frames(&render);
    case COMMAND_NONE:
    case COMMAND_STATUS:
    case COMMAND_WATCH:
    case COMMAND_STOP:
    case COMMAND_LIBRARY:
    case COMMAND_SCAN:
    case COMMAND_DEVELOP:
    case COMMAND_FOCUSMAP:
    case COMMAND_FAULTY:
    case COMMAND_LOG:
    case COMMAND_MICROCODE:
    case COMMAND_SETUP:
    case COMMAND_HELP:
      break;
  }
  return QX_CLI_EXIT_BAD_COMMAND_LINE;
}

static qx_cli_exit exchange_the_focus_map(qx_cli_client* client,
                                          const options* chosen) {
  qx_cli_focusmap_options focusmap = {
    strcmp(chosen->focusmap_action_or_null, "put") == 0 ? QX_CLI_FOCUSMAP_PUT
                                                        : QX_CLI_FOCUSMAP_GET,
    chosen->focusmap_file_or_null, chosen->is_take_over, chosen->is_json};
  return qx_cli_focusmap(client, &focusmap);
}

static qx_cli_exit exchange_the_faulty_pixels(qx_cli_client* client,
                                              const options* chosen) {
  qx_cli_faulty_options faulty = {
    strcmp(chosen->faulty_action_or_null, "put") == 0 ? QX_CLI_FAULTY_PUT
                                                      : QX_CLI_FAULTY_GET,
    chosen->faulty_file_or_null, chosen->is_take_over, chosen->is_json};
  return qx_cli_faulty(client, &faulty);
}

static qx_cli_exit run_the_microcode_step(qx_cli_client* client,
                                          const options* chosen) {
  if(strcmp(chosen->microcode_action_or_null, "status") == 0) {
    return qx_cli_microcode_status(client, chosen->is_json);
  }
  qx_cli_microcode_options microcode = {chosen->microcode_file_or_null,
                                        chosen->is_take_over, chosen->is_json,
                                        &g_stop_requested};
  return qx_cli_microcode_send(client, &microcode);
}

static qx_cli_exit set_up_wifi(qx_cli_client* client, const options* chosen) {
  qx_cli_setup_options setup = {ADDRESS_OPTION, chosen->ssid_or_null,
                                chosen->password_file_or_null, chosen->is_json,
                                &g_stop_requested};
  return qx_cli_setup_wifi(client, &setup);
}

static qx_cli_exit run_command(qx_cli_client* client, const options* chosen) {
  switch(chosen->chosen) {
    case COMMAND_STATUS:
      return show_status(client, chosen->is_json);
    case COMMAND_WATCH:
      return watch_tasks(client, chosen->is_json);
    case COMMAND_STOP:
      return stop_tasks(client, chosen);
    case COMMAND_SCAN:
      return scan(client, chosen);
    case COMMAND_FOCUSMAP:
      return exchange_the_focus_map(client, chosen);
    case COMMAND_FAULTY:
      return exchange_the_faulty_pixels(client, chosen);
    case COMMAND_MICROCODE:
      return run_the_microcode_step(client, chosen);
    case COMMAND_SETUP:
      return set_up_wifi(client, chosen);
    case COMMAND_LIBRARY:
    case COMMAND_DEVELOP:
    case COMMAND_LIST:
    case COMMAND_RENDER:
    case COMMAND_DELETE:
    case COMMAND_PRINT:
    case COMMAND_LOOK:
    case COMMAND_DUST:
    case COMMAND_LOG:
    case COMMAND_NONE:
    case COMMAND_HELP:
      break;
  }
  return QX_CLI_EXIT_BAD_COMMAND_LINE;
}

int main(int argc, char** argv) {
  options chosen;
  const char* mistake = NULL;
  if(read_command_line(argc, argv, &chosen, &mistake) == false) {
    return refuse_command_line(mistake);
  }
  if(chosen.chosen == COMMAND_HELP) {
    print_usage(stdout);
    return QX_CLI_EXIT_OK;
  }
  if(may_run_the_untested_features_it_asks_for(&chosen) == false) {
    return QX_CLI_EXIT_BAD_COMMAND_LINE;
  }
  if(chosen.chosen == COMMAND_LOG)
    return qx_cli_log_print(chosen.log_file_or_null);
  if(chosen.chosen == COMMAND_LIBRARY) return init_library(&chosen);
  if(chosen.chosen == COMMAND_DEVELOP) return develop(&chosen);
  if(is_library_viewer_command(chosen.chosen)) {
    return run_library_viewer_command(&chosen);
  }
  catch_stop_signals();
  qx_cli_client client;
  qx_cli_exit set_up = set_up_client(&chosen, &client);
  if(set_up != QX_CLI_EXIT_OK) return set_up;
  qx_cli_exit result = run_command(&client, &chosen);
  qx_cli_client_close(&client);
  return result;
}
