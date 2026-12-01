/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_queue: the review's queue rules (review.js's, checked against the
 * page's JS in node when they moved), and the label hash Sancho's ledger
 * keeps (sancho/core/sc_ledger.c, compiled in here: the two must agree). */
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_queue.h"
#include "test/ftest.h"

/* sc_ledger.c whole, for sc_ledger_hash_label; its lock is never taken
 * here */
#include "../../../sancho/core/sc_ledger.c"
void sc_lock_init(sc_lock* lock) { (void)lock; }
void sc_lock_destroy(sc_lock* lock) { (void)lock; }
void sc_lock_take(sc_lock* lock) { (void)lock; }
void sc_lock_give(sc_lock* lock) { (void)lock; }

/* call on input gives exactly want */
static int gives(const char* call, const char* input, const char* want) {
  ft_err error;
  char* got = qx_queue(call, input, strlen(input), &error);
  int same = got != NULL && strcmp(got, want) == 0;
  if(!same) fprintf(stderr, "%s gave %s\n", call, got ? got : error.message);
  free(got);
  return same;
}

/* call on input is refused, its error starting with why */
static int refuses(const char* call, const char* input, const char* why) {
  ft_err error;
  char* got = qx_queue(call, input, strlen(input), &error);
  int refused = got == NULL && strncmp(error.message, why, strlen(why)) == 0;
  if(!refused) fprintf(stderr, "%s gave %s\n", call, got ? got : "-");
  free(got);
  return refused;
}

static void test_hash(void) {
  /* Sancho's own vectors (sancho/test/test_ledger.c) */
  CHECK(qx_queue_hash_label("", 0) == 0x811C9DC5u);
  CHECK(qx_queue_hash_label("a", 1) == 0xE40C292Cu);
  CHECK(qx_queue_hash_label("foobar", 6) == 0xBF9CF968u);
  static const char* const LABELS[] = {"2026-11-26_001", "strip",
                                       "Ä Portra 400 \xe2\x80\x94 rouleau 3",
                                       "\xf0\x9f\x8e\x9e", "x\ty\nz"};
  for(size_t i = 0; i < sizeof LABELS / sizeof LABELS[0]; i++) {
    CHECK(qx_queue_hash_label(LABELS[i], strlen(LABELS[i])) ==
          sc_ledger_hash_label(LABELS[i]));
  }
  /* "a" is 3826002220; a record of another scan is not this one's */
  CHECK(gives("ledger",
              "{\"label\":\"a\",\"ledger\":[{\"scan\":1},{\"scan\":3826002220},"
              "{\"scan\":\"3826002220\"},7,{\"scan\":3826002220}]}",
              "[1,4]"));
  CHECK(gives("ledger", "{\"label\":\"a\",\"ledger\":null}", "[]"));
  CHECK(refuses("ledger", "{\"label\":\"a\",\"ledger\":[null]}",
                "Cannot read properties of null"));
}

/* frames 1-5: 1 done, 2 queued (task 7), 3 to retry, 4 confirmed, 5
 * skipped; 6 written, rescanned, scanning */
static const char* const PAGE =
  "\"frames\":[1,2,3,4,5],\"dec\":{\"1\":\"confirmed\",\"2\":\"confirmed\","
  "\"3\":\"confirmed\",\"4\":\"confirmed\",\"5\":\"skipped\"},"
  "\"landed\":[1,6],\"rescan\":[6],\"scanning\":[6],\"failed\":[3],"
  "\"tasks\":[{\"id\":7,\"kind\":\"share\",\"state\":\"queued\","
  "\"closed\":false,\"frames\":[2]},{\"id\":8,\"kind\":\"preview\","
  "\"state\":\"running\",\"closed\":false,\"frames\":[4]}]";

/* a frame's state once each decision is set: the decision itself, or its
 * state when that stays (queued, scanning, done) */
#define AFTER_DECISION                                               \
  ",\"after\":{\"confirmed\":\"confirmed\",\"skipped\":\"skipped\"," \
  "\"pending\":\"pending\"}"
#define AFTER_ALL(state)                                         \
  ",\"after\":{\"confirmed\":\"" state "\",\"skipped\":\"" state \
  "\",\"pending\":\"" state "\"}"

static void test_table(void) {
  char input[1024];
  snprintf(input, sizeof input, "{%s}", PAGE);
  CHECK(gives(
    "table", input,
    "{\"state\":{\"1\":\"done\",\"2\":\"queued\",\"3\":\"retry\",\"4\":"
    "\"confirmed\",\"5\":\"skipped\"},\"todo\":[4],\"started\":[1,2,6],"
    "\"bat\":\"Scanning \xc2\xb7 1 frame left\",\"clear\":true,\"decide\":{"
    "\"1\":{\"next\":null,\"confirmed\":\"set\",\"skipped\":\"set\","
    "\"pending\":\"frame 1 is done: its decision stays\"" AFTER_ALL(
      "done") "},\"2\":{\"next\":null,\"confirmed\":\"set\",\"skipped\":"
              "\"unconfirm\",\"pending\":\"unconfirm\"" AFTER_ALL(
                "queued") "},\"3\":{\"next\":null,\"confirmed\":\"set\","
                          "\"skipped\":\"set\","
                          "\"pending\":\"set\"" AFTER_DECISION
                          "},\"4\":{\"next\":null,\"confirmed\":\"set\","
                          "\"skipped\":\"set\","
                          "\"pending\":\"set\"" AFTER_DECISION
                          "},\"5\":{\"next\":null,\"confirmed\":\"set\","
                          "\"skipped\":\"set\","
                          "\"pending\":\"set\"" AFTER_DECISION "}}}"));
  /* the next pending frame wraps; a running task refuses with Stop */
  CHECK(gives(
    "table",
    "{\"frames\":[3,1,2],\"dec\":{\"2\":\"confirmed\"},\"tasks\":[{\"id\":1,"
    "\"kind\":\"share\",\"state\":\"running\",\"frames\":[2,9]}]}",
    "{\"state\":{\"3\":\"pending\",\"1\":\"pending\",\"2\":\"queued\"},"
    "\"todo\":[],\"started\":[2],\"bat\":\"Scanning \xc2\xb7 2 frames left\","
    "\"clear\":false,\"decide\":{\"3\":{\"next\":1,\"confirmed\":\"set\","
    "\"skipped\":\"set\",\"pending\":\"set\"" AFTER_DECISION
    "},\"1\":{\"next\":3,\"confirmed\":\"set\",\"skipped\":\"set\","
    "\"pending\":\"set\"" AFTER_DECISION
    "},\"2\":{\"next\":3,\"confirmed\":\"set\",\"skipped\":\"frame 2 is "
    "in the job scanning now: Stop ends that job (its frames to retry)\","
    "\"pending\":\"frame 2 is in the job scanning now: Stop ends that job "
    "(its frames to retry)\"" AFTER_ALL("queued") "}}}"));
}

static void test_step(void) {
  /* a stale snapshot: nothing */
  CHECK(gives("step",
              "{\"q\":{\"boot\":5,\"rev\":2,\"tasks\":[]},\"last\":{\"boot\":5,"
              "\"rev\":3}}",
              "{\"do\":[]}"));
  /* another run: its tasks go; not on the review: seen only */
  CHECK(gives("step",
              "{\"q\":{\"boot\":6,\"rev\":0,\"tasks\":[{\"id\":1,\"state\":"
              "\"queued\"},{\"id\":2,\"state\":\"done\"}]},\"last\":{\"boot\":"
              "5,\"rev\":9},\"live\":[4],\"strip\":\"s\",\"review\":false}",
              "{\"do\":[[\"newRun\"],[\"seen\",[1]],[\"warn\"]]}"));
  /* a viewer */
  CHECK(gives("step",
              "{\"q\":{\"tasks\":[]},\"last\":{},\"strip\":\"s\",\"review\":"
              "true,\"control\":false}",
              "{\"do\":[[\"seen\",[]],[\"warn\"],[\"viewer\"]]}"));
  /* a task seen first waiting (kept: its body), one that ended unseen
   * (its confirmed frame not written to retry), a queued one dropped
   * elsewhere, a slot freed while full */
  CHECK(gives(
    "step",
    "{\"q\":{\"boot\":1,\"rev\":4,\"tasks\":[{\"id\":3,\"strip\":\"s\","
    "\"kind\":\"share\",\"name\":\"w01_h0000000a\",\"state\":\"waiting\","
    "\"frames\":[1],\"crops\":2},{\"id\":4,\"strip\":\"s\",\"kind\":"
    "\"share\",\"name\":\"w02_h0000000b\",\"state\":\"failed\",\"reason\":"
    "\"x\",\"frames\":[2,5]},{\"id\":9,\"strip\":\"t\",\"state\":\"queued\"}]},"
    "\"last\":{\"boot\":1,\"rev\":3},\"live\":[2,3],\"strip\":\"s\","
    "\"review\":true,\"control\":true,\"reviewed\":\"s\",\"full\":1,"
    "\"landed\":[5],\"dec\":{\"2\":\"confirmed\",\"5\":\"confirmed\"},"
    "\"tasks\":[{\"id\":2,\"kind\":\"share\",\"state\":\"queued\"}],"
    "\"kept\":[{\"body\":{\"a\":1},\"sharp\":[[0.1,2]],\"fm\":{\"src\":"
    "\"map\"}},null,null],\"now\":1000}",
    "{\"do\":[[\"seen\",[3,9]],[\"warn\"],[\"new\",{\"id\":3,\"kind\":"
    "\"share\",\"op\":\"scan\",\"name\":\"w01_h0000000a\",\"state\":"
    "\"waiting\",\"srv\":\"waiting\",\"frames\":[1],\"body\":{\"a\":1},"
    "\"sharp\":[[0.10000000000000001,2]],\"more\":[],\"src\":\"map\"},"
    "[[\"keys\"],[\"wait\"]]],[\"set\",3,{\"srv\":\"waiting\",\"crops\":2,"
    "\"wait\":[2,1000],\"state\":\"waiting\"},[[\"reason\"]]],[\"keep\",3],"
    "[\"pull\",3],[\"follow\",3],[\"answer\",3],[\"new\",{\"id\":4,\"kind\":"
    "\"share\",\"op\":\"scan\",\"name\":\"w02_h0000000b\",\"state\":"
    "\"failed\",\"srv\":\"failed\",\"frames\":[2,5],\"sharp\":[],\"more\":[],"
    "\"closed\":1,\"seenEnded\":1},[[\"body\"],[\"keys\"],[\"wait\"]]],"
    "[\"fail\",2],[\"drop\",2],[\"show\"],[\"start\"]]}"));
  /* a task this page follows ends: done once; the preview stays running */
  CHECK(gives(
    "step",
    "{\"q\":{\"tasks\":[{\"id\":1,\"strip\":\"s\",\"kind\":\"preview\","
    "\"state\":\"done\",\"crops\":0},{\"id\":2,\"strip\":\"s\",\"state\":"
    "\"stopped\"}]},\"last\":{},\"strip\":\"s\",\"review\":true,\"control\":"
    "true,\"reviewed\":\"s\",\"took_over\":[2],\"tasks\":[{\"id\":1,\"kind\":"
    "\"preview\",\"state\":\"running\"},{\"id\":2,\"kind\":\"share\","
    "\"state\":\"running\",\"ending\":true}],\"kept\":[null,null]}",
    "{\"do\":[[\"seen\",[]],[\"warn\"],[\"set\",1,{\"srv\":\"done\","
    "\"crops\":0},[[\"reason\"]]],[\"pull\",1],[\"set\",1,{\"ending\":1},[]],"
    "[\"done\",1],[\"set\",2,{\"srv\":\"stopped\",\"state\":\"stopped\"},"
    "[[\"reason\"],[\"crops\"]]],[\"show\"]]}"));
}

static void test_recover(void) {
  CHECK(gives(
    "recover",
    "{\"frames\":[1,2,3,4],\"dec\":{\"1\":\"confirmed\",\"2\":\"confirmed\","
    "\"3\":\"confirmed\",\"4\":\"confirmed\"},\"landed\":[],\"tasks\":[],"
    "\"strip\":\"s\",\"q\":{\"boot\":1,\"tasks\":[{\"id\":65537,\"strip\":"
    "\"s\",\"state\":\"running\",\"frames\":[1]},{\"id\":5,\"strip\":\"s\","
    "\"state\":\"running\",\"frames\":[2]}]},\"ring\":[{\"boot\":1,\"id\":1,"
    "\"kind\":\"share\",\"frame\":1,\"result\":\"failed\",\"reason\":\"lost\"},"
    "{\"boot\":1,\"id\":1,\"kind\":\"share\",\"frame\":1,\"result\":\"x\"},"
    "{\"boot\":1,\"id\":3,\"kind\":\"share\",\"frame\":3,\"result\":\"done\"}],"
    "\"keys\":[\"1.1\",\"1.1\",\"1.3\"],\"said\":[\"1.3\"],\"boot\":1,"
    "\"writing\":[[4]],\"led_failed\":[]}",
    "{\"said\":[0],\"text\":\"while away: frame 1 failed (lost)\",\"left\":"
    "[1,3]}"));
}

static void test_files(void) {
  /* a name's last task; this run's above an earlier one's */
  CHECK(gives("winFiles",
              "{\"wholes\":[[\"w01_h0123abcd\",9,1],[\"strip\",3,2],"
              "[\"w02.03_h0123abcd_g2\",4,2],[\"w01_h0123abcd\",2,2],"
              "[\"w1_h0123abcd\",1,2]],\"boot\":2}",
              "[3,2]"));
  CHECK(gives("spoolSweep",
              "{\"spools\":[[\"strip\",1,1],[\"w01_h0123abcd\",4,2],"
              "[\"w02_h0123abcd\",5,2],[\"w03_h0123abcd\",6,1],[\"x\"],"
              "[\"w03_h0123abcd\",6,2]],\"boot\":2,"
              "\"tasks\":[[4,\"running\"],[6,\"done\"]],\"wholes\":"
              "[[\"w02_h0123abcd\",5,2]],\"landed\":[1]}",
              "{\"have\":[\"w01_h0123abcd\",\"w02_h0123abcd\"],\"gone\":"
              "[\"w03_h0123abcd\"]}"));
}

static void test_undo(void) {
  CHECK(gives("undoTrim", "{\"up\":[1,2],\"re\":[3]}", "{\"up\":0,\"re\":0}"));
  /* the bytes cap: up's bottom first, then re's, one always kept */
  CHECK(gives("undoTrim", "{\"up\":[100000,100000],\"re\":[100000]}",
              "{\"up\":2,\"re\":0}"));
  CHECK(gives("undoTrim", "{\"up\":[],\"re\":[300000,300000]}",
              "{\"up\":0,\"re\":1}"));
  char input[512] = "{\"up\":[0";
  for(int i = 1; i < QX_QUEUE_UNDO_MAX + 3; i++) strcat(input, ",0");
  strcat(input, "],\"re\":[]}");
  CHECK(gives("undoTrim", input, "{\"up\":3,\"re\":0}"));
  char refusal[1024];
  snprintf(refusal, sizeof refusal,
           "{%s,\"changed\":[5,6,2],\"before\":[6],\"dir\":-1}", PAGE);
  CHECK(gives("undoRefusal", refusal,
              "{\"text\":\"frame 2 is queued since: undo would change it\"}"));
  snprintf(refusal, sizeof refusal,
           "{%s,\"changed\":[1],\"before\":[],\"dir\":1}", PAGE);
  CHECK(gives("undoRefusal", refusal,
              "{\"text\":\"frame 1 is done since: redo would change it\"}"));
  CHECK(gives("nearest", "{\"frames\":[[0,10],[20,10],[40,10]],\"f\":[24,4]}",
              "1"));
  CHECK(gives("nearest", "{\"frames\":[[0,10],[20,10]],\"f\":[10,10]}", "0"));
  CHECK(refuses("nearest", "{\"frames\":[],\"f\":[1,1]}", "Reduce of empty"));
  CHECK(refuses("other", "{}", "no queue call other"));
}

int main(void) {
  test_hash();
  test_table();
  test_step();
  test_recover();
  test_files();
  test_undo();
  return TEST_DONE();
}
