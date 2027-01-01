include ../../mk/once.mk
TLA_JAR ?= $(HOME)/.local/opt/tla/tla2tools.jar
TLC = java -XX:+UseParallelGC -Xmx1g -cp $(TLA_JAR) tlc2.TLC -workers 2 \
	-cleanup -metadir $(STATES)
STATES = states
DOUBLE_SCAN_FOUND = Invariant NoFrameScannedTwiceInOneBoot is violated

check: check-queue-recovery check-frame-numbers

check-queue-recovery: QueueRecovery.tla QueueRecovery.cfg
	$(ONCE) $(TLC) -config QueueRecovery.cfg QueueRecovery.tla

check-frame-numbers: FrameNumbers.tla FrameNumbers.cfg
	$(ONCE) $(TLC) -config FrameNumbers.cfg FrameNumbers.tla

check-unguarded: QueueRecovery.tla QueueRecoveryUnguarded.cfg
	$(TLC) -config QueueRecoveryUnguarded.cfg QueueRecovery.tla

check-guard-matters: QueueRecovery.tla QueueRecoveryUnguarded.cfg
	@out=$$($(TLC) -config QueueRecoveryUnguarded.cfg QueueRecovery.tla 2>&1); \
	if echo "$$out" | grep -q "$(DOUBLE_SCAN_FOUND)"; then \
	  echo "tla: without the open-job guard the model finds the double scan"; \
	else \
	  echo "$$out"; \
	  echo "tla: the unguarded model should break NoFrameScannedTwiceInOneBoot"; \
	  exit 1; \
	fi

.PHONY: check check-queue-recovery check-frame-numbers check-unguarded \
	check-guard-matters
