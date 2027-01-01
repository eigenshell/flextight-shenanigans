/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_dust_frames.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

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

static bool choose_the_frames(ftw* engine, const qx_cli_render_options* options,
                              const qx_cli_place* place,
                              qx_cli_dust_choice* chosen) {
  ft_err error = {""};
  qx_json* read =
    qx_cli_library_read_state(engine, options->library_folder, place, &error);
  if(read == NULL) {
    fprintf(stderr, "qx: %s\n", error.message);
    return false;
  }
  bool is_opened = qx_cli_library_is_opened_or_say_why(place, read);
  const qx_json* scan = qx_json_get(read, "scan");
  int32_t frame = options->frame_or_0_for_the_unrendered;
  if(is_opened && frame > 0) {
    qx_cli_dust_choose_one_frame(qx_cli_library_frame_or_null(scan, frame),
                                 frame, chosen);
  } else if(is_opened) {
    qx_cli_dust_choose_every_scanned_frame(scan, chosen);
  }
  qx_json_free(read);
  return is_opened;
}

static int32_t keep_dust_removal_on(ftw* engine, const char* library_folder,
                                    const qx_cli_place* place,
                                    const qx_cli_dust_choice* chosen,
                                    ft_err* error) {
  for(uint32_t index = 0; index < chosen->kept_on_count; index++) {
    if(qx_cli_look_keep_dust_on(engine, library_folder, place,
                                chosen->kept_on[index], error) != 0) {
      return -1;
    }
  }
  return 0;
}

static qx_cli_exit dust_a_preview(ftw* engine,
                                  const qx_cli_render_options* options,
                                  const qx_cli_place* place) {
  ft_err error = {""};
  qx_cli_dust_choice chosen = {{0}, 0, {0}, 0};
  if(choose_the_frames(engine, options, place, &chosen) == false) {
    return QX_CLI_EXIT_FAILED;
  }
  if(keep_dust_removal_on(engine, options->library_folder, place, &chosen,
                          &error) != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  if(chosen.rendered_count == 0) {
    fprintf(stderr,
            "qx: scan %s: every scanned frame has its JPEG with dust "
            "removal: nothing rendered\n",
            place->id);
    return QX_CLI_EXIT_OK;
  }
  return qx_cli_render_frames(engine, options->library_folder, place,
                              chosen.rendered, chosen.rendered_count,
                              options->is_json);
}

qx_cli_exit qx_cli_dust_frames(const qx_cli_render_options* options) {
  ftw* engine = ftw_new();
  if(engine == NULL) {
    fprintf(stderr, "qx: out of memory for the engine\n");
    return QX_CLI_EXIT_FAILED;
  }
  ft_err error = {""};
  qx_cli_render_options chosen = *options;
  char adapter_name[QX_CLI_GPU_ADAPTER_NAME_BYTES];
  qx_cli_place* places = NULL;
  uint32_t count = 0;
  qx_cli_exit exit_code = QX_CLI_EXIT_OK;
  if(qx_cli_dust_open_the_gpu(adapter_name, &error) != 0 ||
     qx_cli_viewer_find_places(
       engine, options->library_folder, options->scan_name,
       options->frame_or_0_for_the_unrendered,
       &chosen.frame_or_0_for_the_unrendered, &places, &count, &error) != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    exit_code = QX_CLI_EXIT_FAILED;
  }
  for(uint32_t index = 0; index < count; index++) {
    if(dust_a_preview(engine, &chosen, &places[index]) != QX_CLI_EXIT_OK) {
      exit_code = QX_CLI_EXIT_FAILED;
    }
  }
  free(places);
  ftw_free(engine);
  return exit_code;
}
