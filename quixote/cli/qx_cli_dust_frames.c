/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_dust_frames.h"

#include <stdbool.h>
#include <stdio.h>

#include "ftweb.h"
#include "qx_cli_dust.h"
#include "qx_cli_dust_choice.h"
#include "qx_cli_gpu.h"
#include "qx_cli_library.h"
#include "qx_cli_look.h"
#include "qx_cli_viewer.h"
#include "qx_json.h"

typedef char a_dust_choice_fits_one_render
  [QX_CLI_DUST_CHOICE_FRAMES_MAX <= QX_CLI_RENDER_FRAMES_MAX ? 1 : -1];

static int32_t choose_the_frames(ftw* engine,
                                 const qx_cli_render_options* options,
                                 qx_cli_dust_choice* chosen, ft_err* error) {
  if(qx_cli_viewer_check_scan_id(options->scan_id, error) != 0 ||
     qx_cli_library_check(options->library_folder, engine, error) != 0) {
    return -1;
  }
  qx_json* read = qx_cli_viewer_read_scan(engine, options->library_folder,
                                          options->scan_id, error);
  if(read == NULL) return -1;
  const qx_json* scan = qx_json_get(read, "scan");
  int32_t frame = options->frame_or_0_for_the_unrendered;
  int32_t result = 0;
  if(qx_json_string_is(qx_json_get(read, "state"), "ok") == false) {
    result = ft_fail(error, "scan %s: %s: %s", options->scan_id,
                     qx_cli_text_member_or_empty(read, "state"),
                     qx_cli_text_member_or_empty(read, "why"));
  } else if(frame > 0) {
    const qx_json* entry = qx_cli_viewer_frame_or_null(scan, frame);
    if(entry == NULL) {
      result =
        ft_fail(error, "scan %s has no frame %d", options->scan_id, (int)frame);
    } else {
      qx_cli_dust_choose_one_frame(entry, frame, chosen);
    }
  } else {
    qx_cli_dust_choose_every_scanned_frame(scan, chosen);
  }
  qx_json_free(read);
  return result;
}

static int32_t keep_dust_removal_on(ftw* engine,
                                    const qx_cli_render_options* options,
                                    const qx_cli_dust_choice* chosen,
                                    ft_err* error) {
  for(uint32_t index = 0; index < chosen->kept_on_count; index++) {
    if(qx_cli_look_keep_dust_on(engine, options->library_folder,
                                options->scan_id, chosen->kept_on[index],
                                error) != 0) {
      return -1;
    }
  }
  return 0;
}

qx_cli_exit qx_cli_dust_frames(const qx_cli_render_options* options) {
  ftw* engine = ftw_new();
  if(engine == NULL) {
    fprintf(stderr, "qx: out of memory for the engine\n");
    return QX_CLI_EXIT_FAILED;
  }
  ft_err error = {""};
  qx_cli_dust_choice chosen = {{0}, 0, {0}, 0};
  char adapter_name[QX_CLI_GPU_ADAPTER_NAME_BYTES];
  int32_t result = qx_cli_dust_open_the_gpu(adapter_name, &error);
  if(result == 0) result = choose_the_frames(engine, options, &chosen, &error);
  if(result == 0)
    result = keep_dust_removal_on(engine, options, &chosen, &error);
  qx_cli_exit exit_code = QX_CLI_EXIT_FAILED;
  if(result != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
  } else if(chosen.rendered_count == 0) {
    fprintf(stderr,
            "qx: scan %s: every scanned frame has its JPEG with dust "
            "removal: nothing rendered\n",
            options->scan_id);
    exit_code = QX_CLI_EXIT_OK;
  } else {
    exit_code = qx_cli_render_frames(engine, options->library_folder,
                                     options->scan_id, chosen.rendered,
                                     chosen.rendered_count, options->is_json);
  }
  ftw_free(engine);
  return exit_code;
}
