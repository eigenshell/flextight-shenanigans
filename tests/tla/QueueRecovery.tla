---------------------------- MODULE QueueRecovery ----------------------------
EXTENDS Naturals, Sequences, FiniteSets

CONSTANTS Frames, MaxBoots, MaxTasksPerBoot, LedgerIdWrap, LedgerSize, MaxAways,
          PageGuardsRequeueWithOpenJob

Ended(state) == state \in {"done", "failed"}
LedgerIdOf(id) == id % LedgerIdWrap

VARIABLES boot, nextId, queue, ledger,
          isPagePresent, written, openJobs, retryable, aways, doneScans

vars == <<boot, nextId, queue, ledger,
          isPagePresent, written, openJobs, retryable, aways, doneScans>>

Init ==
  /\ boot = 1
  /\ nextId = 1
  /\ queue = {}
  /\ ledger = <<>>
  /\ isPagePresent = TRUE
  /\ written = {}
  /\ openJobs = {}
  /\ retryable = Frames
  /\ aways = 0
  /\ doneScans = [f \in Frames |-> 0]

TypeOK ==
  /\ queue \subseteq [id : Nat, frame : Frames,
                      state : {"queued", "running", "done", "failed"}]
  /\ openJobs \subseteq [id : Nat, frame : Frames, boot : Nat]
  /\ written \subseteq Frames
  /\ retryable \subseteq Frames

HasOpenJob(f) == \E job \in openJobs : job.frame = f

QueueFrame(f) ==
  /\ isPagePresent
  /\ f \in retryable
  /\ f \notin written
  /\ ~HasOpenJob(f)
  /\ nextId <= MaxTasksPerBoot
  /\ queue' = queue \cup {[id |-> nextId, frame |-> f, state |-> "queued"]}
  /\ openJobs' = openJobs \cup {[id |-> nextId, frame |-> f, boot |-> boot]}
  /\ retryable' = retryable \ {f}
  /\ nextId' = nextId + 1
  /\ UNCHANGED <<boot, ledger, isPagePresent, written, aways, doneScans>>

Start(task) ==
  /\ task \in queue
  /\ task.state = "queued"
  /\ ~\E other \in queue : other.state = "running"
  /\ queue' = (queue \ {task}) \cup {[task EXCEPT !.state = "running"]}
  /\ UNCHANGED <<boot, nextId, ledger, isPagePresent, written, openJobs,
                 retryable, aways, doneScans>>

LedgerAfterAdding(record) ==
  IF Len(ledger) < LedgerSize THEN Append(ledger, record)
  ELSE Append(Tail(ledger), record)

Finish(task, end) ==
  /\ task \in queue
  /\ task.state = "running"
  /\ queue' = (queue \ {task}) \cup {[task EXCEPT !.state = end]}
  /\ ledger' = LedgerAfterAdding([boot |-> boot, low |-> LedgerIdOf(task.id),
                                  frame |-> task.frame, end |-> end])
  /\ doneScans' = IF end = "done"
                    THEN [doneScans EXCEPT ![task.frame] = @ + 1]
                    ELSE doneScans
  /\ UNCHANGED <<boot, nextId, isPagePresent, written, openJobs, retryable,
                 aways>>

JobOf(task) == {job \in openJobs : job.id = task.id /\ job.boot = boot}

PullDone(task) ==
  /\ isPagePresent
  /\ task \in queue
  /\ task.state = "done"
  /\ JobOf(task) # {}
  /\ written' = written \cup {task.frame}
  /\ openJobs' = openJobs \ JobOf(task)
  /\ UNCHANGED <<boot, nextId, queue, ledger, isPagePresent, retryable, aways,
                 doneScans>>

SeeFailed(task) ==
  /\ isPagePresent
  /\ task \in queue
  /\ task.state = "failed"
  /\ JobOf(task) # {}
  /\ openJobs' = openJobs \ JobOf(task)
  /\ retryable' = retryable \cup {task.frame}
  /\ UNCHANGED <<boot, nextId, queue, ledger, isPagePresent, written, aways,
                 doneScans>>

Reboot ==
  /\ boot < MaxBoots
  /\ boot' = boot + 1
  /\ nextId' = 1
  /\ queue' = {}
  /\ ledger' = <<>>
  /\ isPagePresent' = FALSE
  /\ UNCHANGED <<written, openJobs, retryable, aways, doneScans>>

GoAway ==
  /\ isPagePresent
  /\ aways < MaxAways
  /\ isPagePresent' = FALSE
  /\ aways' = aways + 1
  /\ UNCHANGED <<boot, nextId, queue, ledger, written, openJobs, retryable,
                 doneScans>>

IsVanished(job) ==
  job.boot # boot \/ ~\E task \in queue : task.id = job.id

IsOverByLedger(task) ==
  \E i \in 1..Len(ledger) :
    ledger[i].boot = boot /\ ledger[i].low = LedgerIdOf(task.id)

IsBusy(f) ==
  \E task \in queue :
    task.frame = f /\ ~Ended(task.state) /\ ~IsOverByLedger(task)

ComeBack ==
  LET vanished == {job \in openJobs : IsVanished(job)}
      jobsLeft == openJobs \ vanished
      left == {f \in Frames : f \notin written /\ ~IsBusy(f)}
      mayRequeue(f) ==
        ~PageGuardsRequeueWithOpenJob \/ ~\E job \in jobsLeft : job.frame = f
      requeued == {f \in left : mayRequeue(f)}
  IN /\ ~isPagePresent
     /\ isPagePresent' = TRUE
     /\ openJobs' = {job \in jobsLeft : job.frame \notin requeued}
     /\ retryable' = (retryable \cup requeued
                      \cup {job.frame : job \in vanished}) \ written
     /\ UNCHANGED <<boot, nextId, queue, ledger, written, aways, doneScans>>

Next ==
  \/ \E f \in Frames : QueueFrame(f)
  \/ \E task \in queue : Start(task)
  \/ \E task \in queue, end \in {"done", "failed"} : Finish(task, end)
  \/ \E task \in queue : PullDone(task) \/ SeeFailed(task)
  \/ Reboot
  \/ GoAway
  \/ ComeBack

Fairness ==
  /\ WF_vars(ComeBack)
  /\ \A f \in Frames : WF_vars(QueueFrame(f))
  /\ WF_vars(\E task \in queue : Start(task))
  /\ WF_vars(\E task \in queue : Finish(task, "done"))
  /\ WF_vars(\E task \in queue : PullDone(task) \/ SeeFailed(task))

Spec == Init /\ [][Next]_vars /\ Fairness

OneLiveTaskPerFrame ==
  \A f \in Frames :
    Cardinality({task \in queue : task.frame = f /\ ~Ended(task.state)}) <= 1

NoFrameScannedTwiceInOneBoot ==
  \A f \in Frames :
    Cardinality({task \in queue : task.frame = f /\ task.state # "failed"})
      <= 1

EveryFrameWrittenOrTasksExhausted ==
  <>(\A f \in Frames : f \in written \/ nextId > MaxTasksPerBoot)
=============================================================================
