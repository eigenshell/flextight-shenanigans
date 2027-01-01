----------------------------- MODULE FrameNumbers -----------------------------
EXTENDS Naturals, FiniteSets

CONSTANTS Frames, HighestNumber, MaxWindows, NumberOfAFileNoRecordNames

None == 0
NumbersOrNone == None..HighestNumber
Nobody == 0

VARIABLES isPagePresent, inMemory, recorded, files, keptInMemory, keptRecorded,
          window, step, windowsBegun

vars == <<isPagePresent, inMemory, recorded, files, keptInMemory,
          keptRecorded, window, step, windowsBegun>>

Init ==
  /\ isPagePresent = TRUE
  /\ inMemory = [f \in Frames |-> None]
  /\ recorded = [f \in Frames |-> None]
  /\ files = {[frame |-> Nobody, number |-> NumberOfAFileNoRecordNames,
               hasData |-> TRUE]}
  /\ keptInMemory = {}
  /\ keptRecorded = {}
  /\ window = {}
  /\ step = "idle"
  /\ windowsBegun = 0

Highest(numbers) ==
  IF numbers = {} THEN None
  ELSE CHOOSE k \in numbers : \A other \in numbers : other <= k

UsedNumbers ==
  {inMemory[f] : f \in Frames} \cup {file.number : file \in files}

RankAmong(f, set) == Cardinality({other \in set : other <= f})

BeginWindow(frames) ==
  LET unnumbered == {f \in frames : inMemory[f] = None}
  IN /\ isPagePresent
     /\ step = "idle"
     /\ windowsBegun < MaxWindows
     /\ Highest(UsedNumbers) + Cardinality(unnumbered) <= HighestNumber
     /\ inMemory' = [f \in Frames |->
          IF f \in unnumbered
            THEN Highest(UsedNumbers) + RankAmong(f, unnumbered)
            ELSE inMemory[f]]
     /\ window' = [f \in frames |->
          [isNumberedByIt |-> f \in unnumbered, state |-> "waiting"]]
     /\ step' = "number not saved"
     /\ windowsBegun' = windowsBegun + 1
     /\ UNCHANGED <<isPagePresent, recorded, files, keptInMemory,
                    keptRecorded>>

SaveTheNumbers ==
  /\ isPagePresent
  /\ step = "number not saved"
  /\ recorded' = inMemory
  /\ keptRecorded' = keptInMemory
  /\ step' = "writing"
  /\ UNCHANGED <<isPagePresent, inMemory, files, keptInMemory, window,
                 windowsBegun>>

TheNumbersAreNotSaved ==
  /\ isPagePresent
  /\ step = "number not saved"
  /\ inMemory' = [f \in Frames |->
       IF f \in DOMAIN window /\ window[f].isNumberedByIt THEN None
       ELSE inMemory[f]]
  /\ window' = {}
  /\ step' = "idle"
  /\ UNCHANGED <<isPagePresent, recorded, files, keptInMemory, keptRecorded,
                 windowsBegun>>

IsInTheState(f, state) ==
  /\ isPagePresent
  /\ step = "writing"
  /\ f \in DOMAIN window
  /\ window[f].state = state

FileOf(f, hasData) ==
  [frame |-> f, number |-> inMemory[f], hasData |-> hasData]

MakeTheFile(f) ==
  /\ IsInTheState(f, "waiting")
  /\ files' = files \cup {FileOf(f, FALSE)}
  /\ window' = [window EXCEPT ![f].state = "file made"]
  /\ UNCHANGED <<isPagePresent, inMemory, recorded, keptInMemory, keptRecorded,
                 step, windowsBegun>>

CloseTheFile(f) ==
  /\ IsInTheState(f, "file made")
  /\ files' = (files \ {FileOf(f, FALSE)}) \cup {FileOf(f, TRUE)}
  /\ keptInMemory' = keptInMemory \cup {f}
  /\ window' = [window EXCEPT ![f].state = "over"]
  /\ UNCHANGED <<isPagePresent, inMemory, recorded, keptRecorded, step,
                 windowsBegun>>

FailTheFrame(f) ==
  /\ IsInTheState(f, "waiting") \/ IsInTheState(f, "file made")
  /\ files' = files \ {FileOf(f, FALSE)}
  /\ window' = [window EXCEPT ![f].state = "over"]
  /\ UNCHANGED <<isPagePresent, inMemory, recorded, keptInMemory, keptRecorded,
                 step, windowsBegun>>

MayGiveBack(f) ==
  /\ f \in DOMAIN window
  /\ window[f].isNumberedByIt
  /\ f \notin keptInMemory
  /\ inMemory[f] # None
  /\ inMemory[f] \notin {file.number : file \in files}
  /\ inMemory[f] = Highest(UsedNumbers)

IsTheWindowOver == \A f \in DOMAIN window : window[f].state = "over"

GiveBack(f) ==
  /\ isPagePresent
  /\ step = "writing"
  /\ IsTheWindowOver
  /\ MayGiveBack(f)
  /\ inMemory' = [inMemory EXCEPT ![f] = None]
  /\ UNCHANGED <<isPagePresent, recorded, files, keptInMemory, keptRecorded,
                 window, step, windowsBegun>>

EndTheWindow ==
  /\ isPagePresent
  /\ step = "writing"
  /\ IsTheWindowOver
  /\ ~\E f \in Frames : MayGiveBack(f)
  /\ window' = {}
  /\ step' = "idle"
  /\ UNCHANGED <<isPagePresent, inMemory, recorded, files, keptInMemory,
                 keptRecorded, windowsBegun>>

SaveTheRecord ==
  /\ isPagePresent
  /\ step # "number not saved"
  /\ recorded' = inMemory
  /\ keptRecorded' = keptInMemory
  /\ UNCHANGED <<isPagePresent, inMemory, files, keptInMemory, window, step,
                 windowsBegun>>

GoAway ==
  /\ isPagePresent
  /\ isPagePresent' = FALSE
  /\ window' = {}
  /\ step' = "idle"
  /\ UNCHANGED <<inMemory, recorded, files, keptInMemory, keptRecorded,
                 windowsBegun>>

ComeBack ==
  /\ ~isPagePresent
  /\ isPagePresent' = TRUE
  /\ inMemory' = recorded
  /\ keptInMemory' = keptRecorded
  /\ UNCHANGED <<recorded, files, keptRecorded, window, step, windowsBegun>>

Next ==
  \/ \E frames \in SUBSET Frames \ {{}} : BeginWindow(frames)
  \/ SaveTheNumbers
  \/ TheNumbersAreNotSaved
  \/ \E f \in Frames :
       MakeTheFile(f) \/ CloseTheFile(f) \/ FailTheFrame(f) \/ GiveBack(f)
  \/ EndTheWindow
  \/ SaveTheRecord
  \/ GoAway
  \/ ComeBack

Spec == Init /\ [][Next]_vars

AreUnique(numbers) ==
  \A f, other \in Frames :
    numbers[f] # None /\ numbers[f] = numbers[other] => f = other

NoTwoFramesShareANumber == AreUnique(inMemory) /\ AreUnique(recorded)

NoFileHasTheNumberOfAnotherFrame ==
  \A file \in files, f \in Frames :
    /\ recorded[f] = file.number => file.frame = f
    /\ inMemory[f] = file.number => file.frame = f

TheNumberIsRecordedBeforeItsFileExists ==
  \A file \in files :
    file.frame # Nobody => recorded[file.frame] = file.number

WithData == {file \in files : file.hasData}

NoFileWithDataIsLost == [][WithData \subseteq WithData']_vars

TheNumberOfAWrittenFrameNeverChanges ==
  [][\A file \in WithData :
       file.frame # Nobody => recorded'[file.frame] = file.number]_vars
===============================================================================
