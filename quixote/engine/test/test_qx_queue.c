/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_queue.h"
#include "test/ftest.h"

static int call_gives_exactly(const char* call, const char* input,
                              const char* want) {
  ft_err error;
  char* got = qx_queue(call, input, strlen(input), &error);
  int same = got != NULL && strcmp(got, want) == 0;
  if(!same) fprintf(stderr, "%s gave %s\n", call, got ? got : error.message);
  free(got);
  return same;
}

static int call_is_refused_with(const char* call, const char* input,
                                const char* why) {
  ft_err error;
  char* got = qx_queue(call, input, strlen(input), &error);
  int refused = got == NULL && strncmp(error.message, why, strlen(why)) == 0;
  if(!refused) fprintf(stderr, "%s gave %s\n", call, got ? got : "-");
  free(got);
  return refused;
}

static void test_ledger_lists_only_the_records_whose_scan_is_the_labels_hash(
  void) {
  CHECK(call_gives_exactly(
    "ledger",
    "{\"label\":\"a\",\"ledger\":[{\"scan\":1},{\"scan\":3826002220},"
    "{\"scan\":\"3826002220\"},7,{\"scan\":3826002220}]}",
    "[1,4]"));
  CHECK(
    call_gives_exactly("ledger", "{\"label\":\"a\",\"ledger\":null}", "[]"));
  CHECK(call_is_refused_with("ledger", "{\"label\":\"a\",\"ledger\":[null]}",
                             "Cannot read properties of null"));
}

static const char* const PAGE =
  "\"frames\":[1,2,3,4,5],\"dec\":{\"1\":\"confirmed\",\"2\":\"confirmed\","
  "\"3\":\"confirmed\",\"4\":\"confirmed\",\"5\":\"skipped\"},"
  "\"landed\":[1,6],\"rescan\":[6],\"scanning\":[6],\"failed\":[3],"
  "\"tasks\":[{\"id\":7,\"kind\":\"scan\",\"state\":\"queued\","
  "\"closed\":false,\"frames\":[2]},{\"id\":8,\"kind\":\"preview\","
  "\"state\":\"running\",\"closed\":false,\"frames\":[4]}]";

#define AFTER_EACH_DECISION_ITSELF                                   \
  ",\"after\":{\"confirmed\":\"confirmed\",\"skipped\":\"skipped\"," \
  "\"pending\":\"pending\"}"
#define AFTER_EVERY_DECISION_STAYS(state)                        \
  ",\"after\":{\"confirmed\":\"" state "\",\"skipped\":\"" state \
  "\",\"pending\":\"" state "\"}"

static void test_table_of_the_page(void) {
  char input[1024];
  snprintf(input, sizeof input, "{%s}", PAGE);
  CHECK(call_gives_exactly(
    "table", input,
    "{\"state\":{\"1\":\"done\",\"2\":\"queued\",\"3\":\"retry\",\"4\":"
    "\"confirmed\",\"5\":\"skipped\"},\"todo\":[4],\"started\":[1,2,6],"
    "\"job_left\":\"Scanning \xc2\xb7 1 frame "
    "left\",\"clear\":true,\"decide\":{"
    "\"1\":{\"next\":null,\"confirmed\":\"set\",\"skipped\":\"set\","
    "\"pending\":\"frame 1 is done: its decision "
    "stays\"" AFTER_EVERY_DECISION_STAYS(
      "done") "},\"2\":{\"next\":null,\"confirmed\":\"set\",\"skipped\":"
              "\"unconfirm\",\"pending\":"
              "\"unconfirm\"" AFTER_EVERY_DECISION_STAYS(
                "queued") "},\"3\":{\"next\":null,\"confirmed\":\"set\","
                          "\"skipped\":\"set\","
                          "\"pending\":\"set\"" AFTER_EACH_DECISION_ITSELF
                          "},\"4\":{\"next\":null,\"confirmed\":\"set\","
                          "\"skipped\":\"set\","
                          "\"pending\":\"set\"" AFTER_EACH_DECISION_ITSELF
                          "},\"5\":{\"next\":null,\"confirmed\":\"set\","
                          "\"skipped\":\"set\","
                          "\"pending\":\"set\"" AFTER_EACH_DECISION_ITSELF
                          "}},\"button\":{\"1\":\"rescan\",\"2\":\"\","
                          "\"3\":\"retry\",\"4\":\"\",\"5\":\"\"},"
                          "\"retry\":[3],\"may_preview_again\":false}"));
}

static void test_table_next_pending_frame_wraps_and_running_task_needs_stop(
  void) {
  CHECK(call_gives_exactly(
    "table",
    "{\"frames\":[3,1,2],\"dec\":{\"2\":\"confirmed\"},\"tasks\":[{\"id\":1,"
    "\"kind\":\"scan\",\"state\":\"running\",\"frames\":[2,9]}]}",
    "{\"state\":{\"3\":\"pending\",\"1\":\"pending\",\"2\":\"queued\"},"
    "\"todo\":[],\"started\":[2],\"job_left\":\"Scanning \xc2\xb7 2 frames "
    "left\","
    "\"clear\":false,\"decide\":{\"3\":{\"next\":1,\"confirmed\":\"set\","
    "\"skipped\":\"set\",\"pending\":\"set\"" AFTER_EACH_DECISION_ITSELF
    "},\"1\":{\"next\":3,\"confirmed\":\"set\",\"skipped\":\"set\","
    "\"pending\":\"set\"" AFTER_EACH_DECISION_ITSELF
    "},\"2\":{\"next\":3,\"confirmed\":\"set\",\"skipped\":\"frame 2 is "
    "in the job scanning now: Stop ends that job (its frames to retry)\","
    "\"pending\":\"frame 2 is in the job scanning now: Stop ends that job "
    "(its frames to retry)\"" AFTER_EVERY_DECISION_STAYS(
      "queued") "}},\"button\":{\"3\":\"\",\"1\":\"\",\"2\":\"\"},"
                "\"retry\":[],\"may_preview_again\":false}"));
}

static void check_table_ends_with(const char* input, const char* want) {
  ft_err error;
  char* got = qx_queue("table", input, strlen(input), &error);
  const char* end = got != NULL ? strstr(got, ",\"button\":") : NULL;
  bool is_same = end != NULL && strcmp(end, want) == 0;
  if(is_same == false) fprintf(stderr, "table ended %s\n", end ? end : "-");
  CHECK(is_same);
  free(got);
}

static void test_table_offers_retry_and_rescan_by_the_state_shown(void) {
  check_table_ends_with(
    "{\"frames\":[1,2,3,4,5,6,7,8],\"dec\":{\"1\":\"confirmed\","
    "\"2\":\"confirmed\",\"3\":\"confirmed\",\"4\":\"skipped\","
    "\"5\":\"confirmed\",\"6\":\"confirmed\",\"8\":\"confirmed\"},"
    "\"landed\":[1,8],\"rescan\":[8],\"scanning\":[6],\"failed\":[2,4,8],"
    "\"tasks\":[{\"id\":7,\"kind\":\"scan\",\"state\":\"queued\","
    "\"frames\":[5]}]}",
    ",\"button\":{\"1\":\"rescan\",\"2\":\"retry\",\"3\":\"\",\"4\":\"\","
    "\"5\":\"\",\"6\":\"\",\"7\":\"\",\"8\":\"retry\"},"
    "\"retry\":[2,8],\"may_preview_again\":false}");
}

static bool may_preview_again(const char* input) {
  ft_err error;
  char* got = qx_queue("table", input, strlen(input), &error);
  bool may = got != NULL && strstr(got, "\"may_preview_again\":true}") != NULL;
  CHECK(may ||
        (got != NULL && strstr(got, "\"may_preview_again\":false}") != NULL));
  free(got);
  return may;
}

static void test_a_preview_may_be_repeated_until_the_first_confirm(void) {
  CHECK(may_preview_again("{\"frames\":[]}"));
  CHECK(may_preview_again(
    "{\"frames\":[1,2],\"dec\":{\"1\":\"skipped\"},\"record\":["
    "{\"n\":1,\"decision\":\"skipped\",\"raw\":false,\"failed\":false},"
    "{\"n\":2,\"decision\":\"pending\",\"raw\":false,\"failed\":false}]}"));
  CHECK(may_preview_again(
          "{\"frames\":[],\"dec\":{},\"record\":[{\"n\":1,\"decision\":"
          "\"confirmed\",\"raw\":false,\"failed\":false}]}") == false);
  CHECK(may_preview_again("{\"frames\":[1],\"dec\":{\"1\":\"skipped\"},"
                          "\"record\":[{\"n\":1,\"decision\":\"skipped\","
                          "\"raw\":true,\"failed\":false}]}") == false);
  CHECK(may_preview_again("{\"frames\":[1],\"dec\":{\"1\":\"pending\"},"
                          "\"record\":[{\"n\":1,\"decision\":\"pending\","
                          "\"raw\":false,\"failed\":true}]}") == false);
}

static void test_a_confirm_counts_before_it_is_saved_and_until_taken_back(
  void) {
  CHECK(may_preview_again("{\"frames\":[1],\"dec\":{\"1\":\"confirmed\"},"
                          "\"record\":[{\"n\":1,\"decision\":\"pending\","
                          "\"raw\":false,\"failed\":false}]}") == false);
  CHECK(
    may_preview_again("{\"frames\":[1],\"dec\":{\"1\":\"pending\"},"
                      "\"record\":[{\"n\":1,\"decision\":\"confirmed\","
                      "\"raw\":false,\"failed\":false}]}"));
}

static void test_step_on_a_stale_snapshot_does_nothing(void) {
  CHECK(call_gives_exactly(
    "step",
    "{\"q\":{\"boot\":5,\"rev\":2,\"tasks\":[]},\"last\":{\"boot\":5,"
    "\"rev\":3}}",
    "{\"do\":[]}"));
}

static void test_step_of_another_run_off_the_review_only_sees(void) {
  CHECK(call_gives_exactly(
    "step",
    "{\"q\":{\"boot\":6,\"rev\":0,\"tasks\":[{\"id\":1,\"state\":"
    "\"queued\"},{\"id\":2,\"state\":\"done\"}]},\"last\":{\"boot\":"
    "5,\"rev\":9},\"live\":[4],\"strip\":\"s\",\"review\":false}",
    "{\"do\":[[\"newRun\"],[\"seen\",[1]],[\"warn\"]]}"));
}

static void test_step_without_control_is_a_viewer(void) {
  CHECK(call_gives_exactly(
    "step",
    "{\"q\":{\"tasks\":[]},\"last\":{},\"strip\":\"s\",\"review\":"
    "true,\"control\":false}",
    "{\"do\":[[\"seen\",[]],[\"warn\"],[\"viewer\"]]}"));
}

static void
test_step_new_waiting_task_ended_unseen_task_dropped_task_and_freed_slot(void) {
  CHECK(call_gives_exactly(
    "step",
    "{\"q\":{\"boot\":1,\"rev\":4,\"tasks\":[{\"id\":3,\"strip\":\"s\","
    "\"kind\":\"scan\",\"name\":\"w01_h0000000a\",\"state\":\"waiting\","
    "\"frames\":[1],\"crops\":2},{\"id\":4,\"strip\":\"s\",\"kind\":"
    "\"scan\",\"name\":\"w02_h0000000b\",\"state\":\"failed\",\"reason\":"
    "\"x\",\"frames\":[2,5]},{\"id\":9,\"strip\":\"t\",\"state\":\"queued\"}]},"
    "\"last\":{\"boot\":1,\"rev\":3},\"live\":[2,3],\"strip\":\"s\","
    "\"review\":true,\"control\":true,\"reviewed\":\"s\",\"full\":1,"
    "\"landed\":[5],\"dec\":{\"2\":\"confirmed\",\"5\":\"confirmed\"},"
    "\"tasks\":[{\"id\":2,\"kind\":\"scan\",\"state\":\"queued\"}],"
    "\"kept\":[{\"body\":{\"a\":1},\"sharp\":[[0.1,2]],\"fm\":{\"src\":"
    "\"map\"}},null,null],\"now\":1000}",
    "{\"do\":[[\"seen\",[3,9]],[\"warn\"],[\"new\",{\"id\":3,\"kind\":"
    "\"scan\",\"op\":\"scan\",\"name\":\"w01_h0000000a\",\"window\":true,"
    "\"state\":"
    "\"waiting\",\"srv\":\"waiting\",\"frames\":[1],\"body\":{\"a\":1},"
    "\"sharp\":[[0.10000000000000001,2]],\"more\":[],\"src\":\"map\"},"
    "[[\"keys\"],[\"wait\"]]],[\"set\",3,{\"srv\":\"waiting\",\"crops\":2,"
    "\"wait\":[2,1000],\"state\":\"waiting\"},[[\"reason\"]]],[\"keep\",3],"
    "[\"pull\",3],[\"follow\",3],[\"answer\",3],[\"new\",{\"id\":4,\"kind\":"
    "\"scan\",\"op\":\"scan\",\"name\":\"w02_h0000000b\",\"window\":true,"
    "\"state\":"
    "\"failed\",\"srv\":\"failed\",\"frames\":[2,5],\"sharp\":[],\"more\":[],"
    "\"closed\":1,\"seenEnded\":1},[[\"body\"],[\"keys\"],[\"wait\"]]],"
    "[\"fail\",2],[\"drop\",2],[\"show\"],[\"start\"]]}"));
}

static void test_step_followed_task_ends_once_and_preview_stays_running(void) {
  CHECK(call_gives_exactly(
    "step",
    "{\"q\":{\"tasks\":[{\"id\":1,\"strip\":\"s\",\"kind\":\"preview\","
    "\"state\":\"done\",\"crops\":0},{\"id\":2,\"strip\":\"s\",\"state\":"
    "\"stopped\"}]},\"last\":{},\"strip\":\"s\",\"review\":true,\"control\":"
    "true,\"reviewed\":\"s\",\"took_over\":[2],\"tasks\":[{\"id\":1,\"kind\":"
    "\"preview\",\"state\":\"running\"},{\"id\":2,\"kind\":\"scan\","
    "\"state\":\"running\",\"ending\":true}],\"kept\":[null,null]}",
    "{\"do\":[[\"seen\",[]],[\"warn\"],[\"set\",1,{\"srv\":\"done\","
    "\"crops\":0},[[\"reason\"]]],[\"pull\",1],[\"set\",1,{\"ending\":1},[]],"
    "[\"done\",1],[\"set\",2,{\"srv\":\"stopped\",\"state\":\"stopped\"},"
    "[[\"reason\"],[\"crops\"]]],[\"show\"]]}"));
}

static void
test_step_a_task_failed_page_fell_behind_carries_its_reason_and_fails_unseen(
  void) {
  CHECK(call_gives_exactly(
    "step",
    "{\"q\":{\"boot\":1,\"rev\":5,\"tasks\":[{\"id\":1,\"strip\":\"s\","
    "\"kind\":\"scan\",\"name\":\"w01_h0000000a\",\"state\":\"failed\","
    "\"reason\":\"page fell behind\",\"frames\":[1],\"crops\":0},{\"id\":2,"
    "\"strip\":\"s\",\"kind\":\"scan\",\"name\":\"w06_h0000000b\","
    "\"state\":\"failed\",\"reason\":\"page fell behind\",\"frames\":[6]}]},"
    "\"last\":{\"boot\":1,\"rev\":4},\"strip\":\"s\",\"review\":true,"
    "\"control\":true,\"reviewed\":\"s\",\"dec\":{\"1\":\"confirmed\","
    "\"6\":\"confirmed\"},\"tasks\":[{\"id\":1,\"kind\":\"scan\","
    "\"state\":\"running\"}],\"kept\":[null,null]}",
    "{\"do\":[[\"seen\",[]],[\"warn\"],[\"set\",1,{\"srv\":\"failed\","
    "\"reason\":\"page fell behind\",\"crops\":0,\"state\":\"failed\"},[]],"
    "[\"pull\",1],[\"set\",1,{\"ending\":1},[]],[\"done\",1],[\"new\",{"
    "\"id\":2,\"kind\":\"scan\",\"op\":\"scan\",\"name\":"
    "\"w06_h0000000b\",\"window\":true,\"state\":\"failed\",\"srv\":\"failed\","
    "\"frames\":"
    "[6],\"sharp\":[],\"more\":[],\"closed\":1,\"seenEnded\":1},[[\"body\"],"
    "[\"keys\"],[\"wait\"]]],[\"fail\",6],[\"show\"]]}"));
}

static void test_recover_says_what_ended_while_away_and_the_frames_left(void) {
  CHECK(call_gives_exactly(
    "recover",
    "{\"frames\":[1,2,3,4],\"dec\":{\"1\":\"confirmed\",\"2\":\"confirmed\","
    "\"3\":\"confirmed\",\"4\":\"confirmed\"},\"landed\":[],\"tasks\":[],"
    "\"strip\":\"s\",\"q\":{\"boot\":1,\"tasks\":[{\"id\":65537,\"strip\":"
    "\"s\",\"state\":\"running\",\"frames\":[1]},{\"id\":5,\"strip\":\"s\","
    "\"state\":\"running\",\"frames\":[2]}]},\"ring\":[{\"boot\":1,\"id\":1,"
    "\"kind\":\"scan\",\"frame\":1,\"result\":\"failed\",\"reason\":\"lost\"},"
    "{\"boot\":1,\"id\":1,\"kind\":\"scan\",\"frame\":1,\"result\":\"x\"},"
    "{\"boot\":1,\"id\":3,\"kind\":\"scan\",\"frame\":3,\"result\":\"done\"}],"
    "\"keys\":[\"1.1\",\"1.1\",\"1.3\"],\"said\":[\"1.3\"],\"boot\":1,"
    "\"writing\":[[4]],\"led_failed\":[]}",
    "{\"said\":[0],\"text\":\"while away: frame 1 failed (lost)\",\"left\":"
    "[3]}"));
}

#define WINDOW_5_6_FAILED_WHILE_AWAY                                       \
  "\"frames\":[5,6],\"dec\":{\"5\":\"confirmed\",\"6\":\"confirmed\"},"    \
  "\"tasks\":[{\"id\":4,\"kind\":\"scan\",\"state\":\"failed\","           \
  "\"closed\":true,\"frames\":[5,6],\"seenEnded\":true}],\"strip\":\"s\"," \
  "\"q\":{\"boot\":1,\"tasks\":[{\"id\":4,\"strip\":\"s\",\"state\":"      \
  "\"failed\",\"frames\":[5,6]}]},\"ring\":[{\"boot\":1,\"id\":4,"         \
  "\"kind\":\"scan\",\"frame\":5,\"result\":\"failed\",\"reason\":"        \
  "\"page fell behind\"}],\"keys\":[\"1.4\"],\"said\":[],\"boot\":1,"      \
  "\"writing\":[],\"led_failed\":[]"

static void test_recover_names_each_unwritten_frame_of_a_failed_window(void) {
  CHECK(call_gives_exactly(
    "recover", "{\"landed\":[]," WINDOW_5_6_FAILED_WHILE_AWAY "}",
    "{\"said\":[0],\"text\":\"while away: frames 5, 6 failed (page fell "
    "behind)\",\"left\":[5,6]}"));
  CHECK(call_gives_exactly(
    "recover", "{\"landed\":[5]," WINDOW_5_6_FAILED_WHILE_AWAY "}",
    "{\"said\":[0],\"text\":\"while away: frame 6 failed (page fell "
    "behind)\",\"left\":[6]}"));
}

static void test_recover_never_scans_a_failed_frame_again_unsaid(void) {
  CHECK(call_gives_exactly(
    "recover",
    "{\"frames\":[6],\"dec\":{\"6\":\"confirmed\"},\"landed\":[],"
    "\"tasks\":[{\"id\":2,\"kind\":\"scan\",\"state\":\"failed\","
    "\"closed\":true,\"frames\":[6]}],\"strip\":\"s\",\"q\":{\"boot\":1,"
    "\"tasks\":[]},\"ring\":[{\"boot\":1,\"id\":2,\"kind\":\"scan\","
    "\"frame\":6,\"result\":\"failed\",\"reason\":\"page fell behind\"}],"
    "\"keys\":[\"1.2\"],\"said\":[],\"boot\":1,\"writing\":[],"
    "\"led_failed\":[]}",
    "{\"said\":[0],\"text\":\"scanning again: frame 6 failed (page fell "
    "behind)\",\"left\":[6]}"));
  CHECK(call_gives_exactly(
    "recover",
    "{\"frames\":[3,6],\"dec\":{\"3\":\"confirmed\",\"6\":\"confirmed\"},"
    "\"landed\":[],\"tasks\":[],\"strip\":\"s\",\"q\":{\"boot\":1,"
    "\"tasks\":[]},\"ring\":[{\"boot\":1,\"id\":2,\"kind\":\"scan\","
    "\"frame\":6,\"result\":\"failed\",\"reason\":\"scan failed\"},"
    "{\"boot\":1,\"id\":3,\"kind\":\"scan\",\"frame\":3,\"result\":"
    "\"failed\",\"reason\":\"page fell behind\"},{\"boot\":1,\"id\":5,"
    "\"kind\":\"scan\",\"frame\":6,\"result\":\"failed\",\"reason\":"
    "\"page fell behind\"}],\"keys\":[\"1.2\",\"1.3\",\"1.5\"],\"said\":"
    "[\"1.2\",\"1.5\"],\"boot\":1,\"writing\":[],\"led_failed\":[]}",
    "{\"said\":[1,2],\"text\":\"while away: frame 3 failed (page fell "
    "behind) \xc2\xb7 scanning again: frame 6 failed (page fell behind)\","
    "\"left\":[3,6]}"));
  CHECK(call_gives_exactly(
    "recover",
    "{\"frames\":[6],\"dec\":{\"6\":\"confirmed\"},\"landed\":[],"
    "\"tasks\":[],\"strip\":\"s\",\"q\":{\"boot\":1,\"tasks\":[]},"
    "\"ring\":[{\"boot\":1,\"id\":2,\"kind\":\"scan\",\"frame\":6,"
    "\"result\":\"failed\",\"reason\":\"page fell behind\"},{\"boot\":1,"
    "\"id\":5,\"kind\":\"scan\",\"frame\":6,\"result\":\"done\"}],"
    "\"keys\":[\"1.2\",\"1.5\"],\"said\":[\"1.2\",\"1.5\"],\"boot\":1,"
    "\"writing\":[],\"led_failed\":[]}",
    "{\"said\":[],\"text\":\"\",\"left\":[6]}"));
}

static void
test_recover_keeps_a_live_task_busy_past_an_old_record_sharing_its_low_16_id_bits(
  void) {
  CHECK(call_gives_exactly(
    "recover",
    "{\"frames\":[1],\"dec\":{\"1\":\"confirmed\"},\"landed\":[],"
    "\"tasks\":[],\"strip\":\"s\",\"q\":{\"boot\":1,\"tasks\":[{\"id\":"
    "65537,\"strip\":\"s\",\"state\":\"running\",\"frames\":[1]}]},"
    "\"ring\":[{\"boot\":1,\"id\":1,\"kind\":\"scan\",\"frame\":1,"
    "\"result\":\"done\"}],\"keys\":[\"1.1\"],\"said\":[\"1.1\"],"
    "\"boot\":1,\"writing\":[],\"led_failed\":[]}",
    "{\"said\":[],\"text\":\"\",\"left\":[]}"));
}

static void test_win_files_keep_a_names_last_task_this_run_above_earlier(void) {
  CHECK(
    call_gives_exactly("winFiles",
                       "{\"wholes\":[[\"w01_h0123abcd\",9,1],[\"strip\",3,2],"
                       "[\"w02.03_h0123abcd_g2\",4,2],[\"w01_h0123abcd\",2,2],"
                       "[\"w1_h0123abcd\",1,2]],\"boot\":2}",
                       "[3,2]"));
}

static void test_spool_sweep_keeps_working_and_unwritten_drops_the_rest(void) {
  CHECK(call_gives_exactly(
    "spoolSweep",
    "{\"spools\":[[\"strip\",1,1],[\"w01_h0123abcd\",4,2],"
    "[\"w02_h0123abcd\",5,2],[\"w03_h0123abcd\",6,1],[\"x\"],"
    "[\"w03_h0123abcd\",6,2]],\"boot\":2,"
    "\"tasks\":[[4,\"running\"],[6,\"done\"]],\"wholes\":"
    "[[\"w02_h0123abcd\",5,2]],\"landed\":[1]}",
    "{\"have\":[\"w01_h0123abcd\",\"w02_h0123abcd\"],\"gone\":"
    "[\"w03_h0123abcd\"]}"));
}

static void test_undo_trim_under_the_caps_keeps_all(void) {
  CHECK(call_gives_exactly("undoTrim", "{\"up\":[1,2],\"re\":[3]}",
                           "{\"up\":0,\"re\":0}"));
}

static void test_undo_trim_bytes_cap_takes_up_bottom_then_re_keeping_one(void) {
  CHECK(call_gives_exactly("undoTrim",
                           "{\"up\":[100000,100000],\"re\":[100000]}",
                           "{\"up\":2,\"re\":0}"));
  CHECK(call_gives_exactly("undoTrim", "{\"up\":[],\"re\":[300000,300000]}",
                           "{\"up\":0,\"re\":1}"));
}

static void test_undo_trim_entry_cap_is_qx_queue_undo_max(void) {
  char input[512] = "{\"up\":[0";
  for(int i = 1; i < QX_QUEUE_UNDO_MAX_ENTRIES + 3; i++) strcat(input, ",0");
  strcat(input, "],\"re\":[]}");
  CHECK(call_gives_exactly("undoTrim", input, "{\"up\":3,\"re\":0}"));
}

static void test_undo_refusal_names_a_frame_started_since(void) {
  char refusal[1024];
  snprintf(refusal, sizeof refusal,
           "{%s,\"changed\":[5,6,2],\"before\":[6],\"dir\":-1}", PAGE);
  CHECK(call_gives_exactly(
    "undoRefusal", refusal,
    "{\"text\":\"frame 2 is queued since: undo would change it\"}"));
  snprintf(refusal, sizeof refusal,
           "{%s,\"changed\":[1],\"before\":[],\"dir\":1}", PAGE);
  CHECK(call_gives_exactly(
    "undoRefusal", refusal,
    "{\"text\":\"frame 1 is done since: redo would change it\"}"));
}

static void test_nearest_frame_by_middle_first_of_equals(void) {
  CHECK(call_gives_exactly(
    "nearest", "{\"frames\":[[0,10],[20,10],[40,10]],\"f\":[24,4]}", "1"));
  CHECK(call_gives_exactly("nearest",
                           "{\"frames\":[[0,10],[20,10]],\"f\":[10,10]}", "0"));
  CHECK(call_is_refused_with("nearest", "{\"frames\":[],\"f\":[1,1]}",
                             "Reduce of empty"));
  CHECK(call_is_refused_with("nearest", "{\"frames\":[1],\"f\":[1,1]}",
                             "nearest: frame 0 is not an [x, width] pair"));
  CHECK(call_is_refused_with("nearest",
                             "{\"frames\":[[0,10],[1,\"a\"]],\"f\":[1,1]}",
                             "nearest: frame 1 is not an [x, width] pair"));
  CHECK(call_is_refused_with("nearest", "{\"frames\":[[0,10]],\"f\":[1,null]}",
                             "nearest: f is not an [x, width] pair"));
}

static void test_post_sends_rescans_first_then_adds_in_todo_order(void) {
  CHECK(call_gives_exactly(
    "post",
    "{\"frames\":[1,2,3,4],\"dec\":{\"1\":\"confirmed\",\"2\":"
    "\"confirmed\",\"3\":\"confirmed\",\"4\":\"confirmed\"},\"rescan\":[3,1],"
    "\"tasks\":[],\"todo\":[4,3,2,1]}",
    "[{\"frames\":[3,1],\"rescan\":1},{\"frames\":[4,2],\"rescan\":0}]"));
}

static void test_post_drops_a_frame_unconfirmed_or_in_an_open_window(void) {
  CHECK(call_gives_exactly(
    "post",
    "{\"dec\":{\"1\":\"confirmed\",\"2\":\"skipped\",\"3\":\"confirmed\","
    "\"4\":\"confirmed\"},\"rescan\":[],\"tasks\":[{\"id\":7,\"kind\":"
    "\"scan\",\"closed\":false,\"frames\":[3]},{\"id\":8,\"kind\":"
    "\"preview\",\"closed\":false,\"frames\":[4]},{\"id\":9,\"kind\":"
    "\"scan\",\"closed\":true,\"frames\":[1]}],\"todo\":[1,2,3,4]}",
    "[{\"frames\":[1,4],\"rescan\":0}]"));
  CHECK(call_gives_exactly("post", "{\"dec\":{\"2\":\"pending\"},\"todo\":[2]}",
                           "[]"));
}

static void test_queue_refuses_an_unknown_call_and_input_not_json(void) {
  CHECK(call_is_refused_with("table", "{", "unexpected end"));
  CHECK(call_is_refused_with("other", "{}", "no queue call other"));
}

static void test_undo_entry_counts_48_bytes_beside_its_job_text(void) {
  CHECK(call_gives_exactly("undoTrim", "{\"up\":[196512,0],\"re\":[]}",
                           "{\"up\":0,\"re\":0}"));
  CHECK(call_gives_exactly("undoTrim", "{\"up\":[196513,0],\"re\":[]}",
                           "{\"up\":1,\"re\":0}"));
}

static void test_step_keeps_a_queued_task_newer_than_the_snapshot(void) {
  CHECK(call_gives_exactly(
    "step",
    "{\"q\":{\"tasks\":[{\"id\":3,\"strip\":\"s\",\"state\":\"queued\"}]},"
    "\"last\":{},\"strip\":\"s\",\"review\":true,\"control\":true,"
    "\"reviewed\":\"s\",\"tasks\":[{\"id\":3,\"kind\":\"scan\",\"state\":"
    "\"queued\"},{\"id\":4,\"kind\":\"scan\",\"state\":\"queued\"},"
    "{\"id\":2,\"kind\":\"scan\",\"state\":\"queued\"}],\"kept\":[null]}",
    "{\"do\":[[\"seen\",[3]],[\"warn\"],[\"set\",3,{\"srv\":\"queued\","
    "\"state\":\"queued\"},[[\"reason\"],[\"crops\"]]],[\"drop\",2],"
    "[\"show\"]]}"));
}

#define NEWEST_TASK_QUEUED_HERE_AND_NOT_IN_THE_SNAPSHOT(ids_listed_before)     \
  "{\"q\":{\"boot\":1,\"rev\":9,\"tasks\":[]},\"last\":{\"boot\":1,\"rev\":8}" \
  ","                                                                          \
  "\"live\":" ids_listed_before                                                \
  ",\"strip\":\"s\",\"review\":true,"                                          \
  "\"control\":true,\"reviewed\":\"s\",\"tasks\":[{\"id\":3,"                  \
  "\"kind\":\"scan\",\"state\":\"queued\"}],\"kept\":[],\"now\":1}"

static void test_step_drops_the_newest_queued_task_only_once_it_was_listed(
  void) {
  CHECK(call_gives_exactly(
    "step", NEWEST_TASK_QUEUED_HERE_AND_NOT_IN_THE_SNAPSHOT("[3]"),
    "{\"do\":[[\"seen\",[]],[\"warn\"],[\"drop\",3],[\"show\"]]}"));
  CHECK(call_gives_exactly(
    "step", NEWEST_TASK_QUEUED_HERE_AND_NOT_IN_THE_SNAPSHOT("[]"),
    "{\"do\":[[\"seen\",[]],[\"warn\"],[\"show\"]]}"));
}

static void test_step_a_preview_ended_while_live_is_not_closed_unseen(void) {
  CHECK(call_gives_exactly(
    "step",
    "{\"q\":{\"tasks\":[{\"id\":5,\"strip\":\"s\",\"kind\":\"preview\","
    "\"state\":\"done\"}]},\"last\":{},\"strip\":\"s\",\"review\":true,"
    "\"control\":true,\"reviewed\":\"s\",\"preview_live\":true,"
    "\"tasks\":[],\"kept\":[null]}",
    "{\"do\":[[\"seen\",[]],[\"warn\"],[\"new\",{\"id\":5,\"kind\":"
    "\"preview\",\"op\":\"preview\",\"window\":false,\"state\":\"done\","
    "\"srv\":\"done\","
    "\"sharp\":[],\"more\":[]},[[\"name\"],[\"frames\"],[\"body\"],"
    "[\"keys\"],[\"wait\"]]],[\"set\",5,{\"srv\":\"done\"},[[\"reason\"],"
    "[\"crops\"]]],[\"pull\",5],[\"set\",5,{\"ending\":1},[]],[\"done\",5],"
    "[\"show\"]]}"));
}

static void test_step_stamps_a_wait_only_for_crops_not_seen_waiting(void) {
  CHECK(call_gives_exactly(
    "step",
    "{\"q\":{\"tasks\":[{\"id\":3,\"strip\":\"s\",\"kind\":\"scan\","
    "\"state\":\"waiting\",\"crops\":2}]},\"last\":{},\"strip\":\"s\","
    "\"review\":true,\"control\":true,\"reviewed\":\"s\",\"tasks\":[{\"id\":"
    "3,\"kind\":\"scan\",\"state\":\"waiting\",\"wait\":[2],\"body\":true}],"
    "\"kept\":[null],\"now\":5}",
    "{\"do\":[[\"seen\",[3]],[\"warn\"],[\"set\",3,{\"srv\":\"waiting\","
    "\"crops\":2,\"state\":\"waiting\"},[[\"reason\"]]],[\"pull\",3],"
    "[\"follow\",3],[\"answer\",3],[\"show\"]]}"));
  CHECK(call_gives_exactly(
    "step",
    "{\"q\":{\"tasks\":[{\"id\":3,\"strip\":\"s\",\"kind\":\"scan\","
    "\"state\":\"waiting\",\"crops\":4}]},\"last\":{},\"strip\":\"s\","
    "\"review\":true,\"control\":true,\"reviewed\":\"s\",\"tasks\":[{\"id\":"
    "3,\"kind\":\"scan\",\"state\":\"waiting\",\"wait\":[2],\"body\":true}],"
    "\"kept\":[null],\"now\":5}",
    "{\"do\":[[\"seen\",[3]],[\"warn\"],[\"set\",3,{\"srv\":\"waiting\","
    "\"crops\":4,\"wait\":[4,5],\"state\":\"waiting\"},[[\"reason\"]]],"
    "[\"keep\",3],[\"pull\",3],[\"follow\",3],[\"answer\",3],[\"show\"]]}"));
}

static void test_table_keys_a_frame_by_its_js_string(void) {
  static const char INPUT[] =
    "{\"frames\":[0.1],\"dec\":{\"0.1\":\"confirmed\"}}";
  ft_err error;
  char* got = qx_queue("table", INPUT, strlen(INPUT), &error);
  static const char WANT[] = "{\"state\":{\"0.1\":\"confirmed\"}";
  CHECK(got != NULL && strncmp(got, WANT, sizeof WANT - 1) == 0);
  free(got);
}

static void test_step_refuses_to_stamp_a_wait_without_now(void) {
  CHECK(call_is_refused_with(
    "step",
    "{\"q\":{\"tasks\":[{\"id\":3,\"strip\":\"s\",\"kind\":\"scan\","
    "\"state\":\"waiting\",\"crops\":4}]},\"last\":{},\"strip\":\"s\","
    "\"review\":true,\"control\":true,\"reviewed\":\"s\",\"tasks\":[{\"id\":"
    "3,\"kind\":\"scan\",\"state\":\"waiting\",\"wait\":[2],\"body\":true}],"
    "\"kept\":[null]}",
    "step: no now to stamp task 3's wait"));
}

static void test_window_names_are_w_two_digit_frames_h_8_hex_optional_g(void) {
  CHECK(call_gives_exactly(
    "winFiles",
    "{\"wholes\":[[\"w01_h0123abcd\",1,2],[\"w01.02.03_h0123abcd_g12\",2,2],"
    "[\"w01_h0123abc\",3,2],[\"w01_h0123ABCD\",4,2],[\"w01_h0123abcd_g\",5,2],"
    "[\"w01.2_h0123abcd\",6,2],[\"x01_h0123abcd\",7,2],"
    "[\"w01_h0123abcd_x1\",8,2]],\"boot\":2}",
    "[0,1]"));
}

static void test_redo_deletes_only_the_ended_tasks_of_that_name(void) {
  CHECK(call_gives_exactly(
    "redo",
    "{\"strip\":\"s\",\"name\":\"strip\",\"tasks\":["
    "{\"id\":1,\"strip\":\"s\",\"name\":\"strip\",\"state\":\"done\"},"
    "{\"id\":2,\"strip\":\"s\",\"name\":\"strip\",\"state\":\"running\"},"
    "{\"id\":3,\"strip\":\"t\",\"name\":\"strip\",\"state\":\"failed\"},"
    "{\"id\":4,\"strip\":\"s\",\"name\":\"w01_h0000000a\","
    "\"state\":\"stopped\"},"
    "{\"id\":5,\"strip\":\"s\",\"name\":\"strip\",\"state\":\"stopped\"},"
    "{\"id\":6,\"strip\":\"s\",\"name\":\"strip\",\"state\":\"failed\"}]}",
    "{\"delete\":[1,5,6]}"));
  CHECK(call_gives_exactly("redo", "{\"strip\":\"s\",\"name\":\"strip\"}",
                           "{\"delete\":[]}"));
}

static void test_delete_refusal_names_the_first_live_task_of_the_strips(void) {
  CHECK(call_gives_exactly(
    "deleteRefusal",
    "{\"strips\":[\"s\"],\"tasks\":["
    "{\"strip\":\"s\",\"kind\":\"scan\",\"state\":\"done\"},"
    "{\"strip\":\"t\",\"kind\":\"scan\",\"state\":\"running\"},"
    "{\"strip\":\"s\",\"kind\":\"scan\",\"state\":\"stopped\"},"
    "{\"strip\":\"s\",\"kind\":\"preview\",\"state\":\"queued\"},"
    "{\"strip\":\"s\",\"kind\":\"scan\",\"state\":\"running\"}]}",
    "{\"why\":\"s has a preview queued: stop it first\"}"));
  CHECK(call_gives_exactly(
    "deleteRefusal",
    "{\"strips\":[\"F\",\"F.preview2\"],\"tasks\":["
    "{\"strip\":\"F\",\"kind\":\"scan\",\"state\":\"done\"},"
    "{\"strip\":\"F.preview3\",\"kind\":\"scan\",\"state\":\"running\"},"
    "{\"strip\":\"F.preview2\",\"kind\":\"scan\",\"state\":\"running\"}]}",
    "{\"why\":\"F.preview2 has a scan running: stop it first\"}"));
  CHECK(call_gives_exactly(
    "deleteRefusal",
    "{\"strips\":[\"s\"],\"tasks\":["
    "{\"strip\":\"s\",\"kind\":\"scan\",\"state\":\"failed\"}]}",
    "{\"why\":\"\"}"));
  CHECK(call_gives_exactly("deleteRefusal", "{\"strips\":[\"s\"]}",
                           "{\"why\":\"\"}"));
}

#define MANY_MEMBERS 2000
#define MEMBER_BYTES 64

static char* write_object_of_many(const char* before, const char* member_format,
                                  const char* after) {
  size_t capacity =
    strlen(before) + strlen(after) + (size_t)MANY_MEMBERS * MEMBER_BYTES + 1;
  char* text = malloc(capacity);
  CHECK(text != NULL);
  size_t length = (size_t)snprintf(text, capacity, "%s{", before);
  for(int i = 0; i < MANY_MEMBERS; i++) {
    length += (size_t)snprintf(text + length, capacity - length,
                               "%s\"m%d\":", i > 0 ? "," : "", i);
    length +=
      (size_t)snprintf(text + length, capacity - length, member_format, i + 1);
  }
  snprintf(text + length, capacity - length, "}%s", after);
  return text;
}

static void check_answers(const char* call, const char* input) {
  ft_err error;
  char* got = qx_queue(call, input, strlen(input), &error);
  CHECK(got != NULL);
  free(got);
}

static void test_objects_where_lists_belong_stay_inside_their_buffers(void) {
  static const struct {
    const char* call;
    const char* before;
    const char* member;
    const char* after;
  } CASES[] = {
    {"table", "{\"frames\":{\"a\":1,\"b\":2},\"landed\":", "%d", "}"},
    {"table", "{\"tasks\":", "{\"frames\":{\"a\":%d,\"b\":-1}}", "}"},
    {"step", "{\"q\":{\"tasks\":[]},\"last\":{},\"tasks\":", "{\"id\":%d}",
     "}"},
    {"recover", "{\"landed\":[],\"ring\":", "{\"kind\":\"scan\",\"frame\":%d}",
     "}"},
    {"winFiles", "{\"boot\":1,\"wholes\":", "[\"w01_h%08x\",1,1]", "}"},
    {"spoolSweep", "{\"landed\":[],\"spools\":", "[\"w01_h%08x\",1,1]", "}"},
  };
  for(size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
    char* input =
      write_object_of_many(CASES[i].before, CASES[i].member, CASES[i].after);
    check_answers(CASES[i].call, input);
    free(input);
  }
}

int main(void) {
  test_ledger_lists_only_the_records_whose_scan_is_the_labels_hash();
  test_objects_where_lists_belong_stay_inside_their_buffers();
  test_table_of_the_page();
  test_post_sends_rescans_first_then_adds_in_todo_order();
  test_post_drops_a_frame_unconfirmed_or_in_an_open_window();
  test_table_next_pending_frame_wraps_and_running_task_needs_stop();
  test_table_offers_retry_and_rescan_by_the_state_shown();
  test_a_preview_may_be_repeated_until_the_first_confirm();
  test_a_confirm_counts_before_it_is_saved_and_until_taken_back();
  test_step_on_a_stale_snapshot_does_nothing();
  test_step_of_another_run_off_the_review_only_sees();
  test_step_without_control_is_a_viewer();
  test_step_new_waiting_task_ended_unseen_task_dropped_task_and_freed_slot();
  test_step_followed_task_ends_once_and_preview_stays_running();
  test_step_keeps_a_queued_task_newer_than_the_snapshot();
  test_step_a_preview_ended_while_live_is_not_closed_unseen();
  test_step_drops_the_newest_queued_task_only_once_it_was_listed();
  test_step_stamps_a_wait_only_for_crops_not_seen_waiting();
  test_step_refuses_to_stamp_a_wait_without_now();
  test_table_keys_a_frame_by_its_js_string();
  test_step_a_task_failed_page_fell_behind_carries_its_reason_and_fails_unseen();
  test_recover_says_what_ended_while_away_and_the_frames_left();
  test_recover_names_each_unwritten_frame_of_a_failed_window();
  test_recover_never_scans_a_failed_frame_again_unsaid();
  test_recover_keeps_a_live_task_busy_past_an_old_record_sharing_its_low_16_id_bits();
  test_win_files_keep_a_names_last_task_this_run_above_earlier();
  test_window_names_are_w_two_digit_frames_h_8_hex_optional_g();
  test_spool_sweep_keeps_working_and_unwritten_drops_the_rest();
  test_undo_trim_under_the_caps_keeps_all();
  test_undo_trim_bytes_cap_takes_up_bottom_then_re_keeping_one();
  test_undo_trim_entry_cap_is_qx_queue_undo_max();
  test_undo_entry_counts_48_bytes_beside_its_job_text();
  test_undo_refusal_names_a_frame_started_since();
  test_nearest_frame_by_middle_first_of_equals();
  test_queue_refuses_an_unknown_call_and_input_not_json();
  test_redo_deletes_only_the_ended_tasks_of_that_name();
  test_delete_refusal_names_the_first_live_task_of_the_strips();
  return TEST_DONE();
}
