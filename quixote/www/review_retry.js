// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const SCAN_AGAIN_WORDS = { retry: "Retry", rescan: "Rescan" };
const OTHER_STRIP_MAY_BE_IN = "this strip may no longer be in the scanner: press Add scan",
  PREVIEW_IS_STARTING = "the preview is starting";
const isTaskListRead = () => lastQ.boot !== undefined && !waitForTheTaskList;
function whyNoFrameIsScannedAgain() {
  if (startingScan) return A_SCAN_IS_STARTING;
  if (!ctl()) return NO_CONTROL;
  const newest = newestPreviewOf(lastQ.tasks);
  return isTaskListRead() && newest && newest.strip === cur ? "" : OTHER_STRIP_MAY_BE_IN;
}
let isPreviewAgainAsked = false;
function whyThePreviewIsNotRepeated() {
  if (startingScan) return A_SCAN_IS_STARTING;
  if (!ctl()) return NO_CONTROL;
  const newest = newestPreviewOf(lastQ.tasks);
  if (!isTaskListRead() || (newest && newest.strip !== cur)) return OTHER_STRIP_MAY_BE_IN;
  return scanBusy();
}
const isPreviewUnderWay = () =>
  !!pvOpen() || lastQ.tasks.some((t) => t.strip === cur && t.kind === "preview" && !ended(t.state));
const mayPreviewAgain = () =>
  !!openScan && openScanId === cur && stripWhoseReviewHandlesItsQueue === cur && !isPreviewUnderWay() && queueTable.may_preview_again;
const pressToPreviewAgain = () => (queueTable.may_preview_again ? "press Retry preview" : "press Add scan");
function greyWithItsReason(button, why) {
  button.disabled = !!why;
  button.title = why;
}
function retryButtonsShow() {
  if (!$("live")) return;
  if (openScan) qLate(STALE_JOBS);
  const whyNoPreview = whyThePreviewIsNotRepeated() || (isPreviewAgainAsked ? PREVIEW_IS_STARTING : ""),
    holder = $("againholder"),
    wasHolderHidden = holder.hidden;
  $("again").hidden = !mayPreviewAgain();
  greyWithItsReason($("again"), whyNoPreview);
  holder.hidden = $("again").hidden || !isTheHolderUnrecognized();
  greyWithItsReason(holder, whyNoPreview);
  if (wasHolderHidden && !holder.hidden) holdersShowToPreviewAgain();
  const why = whyNoFrameIsScannedAgain();
  $("retryall").hidden = !openScan || queueTable.retry.length < 2;
  greyWithItsReason($("retryall"), why);
  for (const row of jobRows.values())
    for (const button of row.querySelectorAll("button")) greyWithItsReason(button, why);
}
function scanAgainButton(n, kind) {
  const button = document.createElement("button");
  button.textContent = SCAN_AGAIN_WORDS[kind];
  button.setAttribute("aria-label", SCAN_AGAIN_WORDS[kind] + " " + frameSaid(n));
  button.onclick = () => scanFramesAgain([n], kind);
  return button;
}

function scanFramesAgain(numbers, kind) {
  const presses = numbers.map((n) => ({
    n,
    press: actionTaken("frame.decided", { ...decisionNow(n), to: "confirmed", button: SCAN_AGAIN_WORDS[kind] }),
  }));
  return decideInTurn(
    () => {
      const refused = whyNoFrameIsScannedAgain() || (mayQueueFrames() ? undefined : "the scan is not open");
      let isAnyTaken = false;
      for (const { n, press } of presses) {
        if (refused || !press.isOfTheOpenScan() || !frame(n) || queueTable.button[n] !== kind) press.notDone({ refused });
        else {
          press.done({ ...decisionNow(n), changed: true }, [latestBoxLine(n)]);
          frameIsToBeScannedAgain(n, kind);
          isAnyTaken = true;
        }
      }
      if (!isAnyTaken) {
        if (refused) st(refused, 1);
        return;
      }
      qTouch++;
      jobs();
      drawStrip();
      if (frame(sel)) stateCtrls(sel);
      return { start: maybeStart({ isAfterConfirm: true }) };
    },
    (e) => {
      const refused = textForUser(e, "the frame could not be scanned again: try again");
      for (const { press } of presses) press.notDone({ refused });
      st(refused, 1);
    },
  );
}
function frameIsToBeScannedAgain(n, kind) {
  if (kind === "rescan") rescan.add(n);
  framesToRetry.delete(n);
  decisionTaken(n, "confirmed");
  lastDecisionAsked[n] = "confirmed";
  showTheEnginesAfterStateUntilTheNextTable(n, "confirmed");
}
