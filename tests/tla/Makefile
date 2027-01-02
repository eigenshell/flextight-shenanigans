TLA_JAR ?= $(HOME)/.local/opt/tla/tla2tools.jar
STATES = states
PROVEN = build
TLC = java -XX:+UseSerialGC -Xmx256m -cp $(TLA_JAR) tlc2.TLC -workers 1 \
	-cleanup -metadir $(STATES)
DOUBLE_SCAN_FOUND = Invariant NoFrameScannedTwiceInOneBoot is violated

check: $(PROVEN)/QueueRecovery.holds $(PROVEN)/FrameNumbers.holds
check-guard-matters: $(PROVEN)/QueueRecoveryUnguarded.finds-the-double-scan

$(PROVEN)/%.holds: %.tla %.cfg Makefile
	@mkdir -p $(@D)
	$(TLC) -config $*.cfg $*.tla
	@touch $@

check-unguarded: QueueRecovery.tla QueueRecoveryUnguarded.cfg
	$(TLC) -config QueueRecoveryUnguarded.cfg QueueRecovery.tla

$(PROVEN)/QueueRecoveryUnguarded.finds-the-double-scan: QueueRecovery.tla \
		QueueRecoveryUnguarded.cfg Makefile
	@mkdir -p $(@D)
	@out=$$($(TLC) -config QueueRecoveryUnguarded.cfg QueueRecovery.tla 2>&1); \
	if echo "$$out" | grep -q "$(DOUBLE_SCAN_FOUND)"; then \
	  echo "tla: without the open-job guard the model finds the double scan"; \
	else \
	  echo "$$out"; \
	  echo "tla: the unguarded model should break NoFrameScannedTwiceInOneBoot"; \
	  exit 1; \
	fi
	@touch $@

.PHONY: check check-unguarded check-guard-matters
