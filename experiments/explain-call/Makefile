# Invoke from the repository root with make -f experiments/explain-call/Makefile.
include makefile

EXPLAIN_DIR := experiments/explain-call
EXPLAIN_BIN := $(BUILD)/experiments/explain-call
EXPLAIN_OBJS := $(OBJ)/$(EXPLAIN_DIR)/main.o $(OBJ)/$(EXPLAIN_DIR)/resolver_bridge.o
# The bridge compiles native/flow.cpp in its own translation unit to use the
# internal Resolver. Linking the ordinary flow.o as well would duplicate it.
EXPLAIN_NATIVE_OBJS := $(filter-out $(OBJ)/native/flow.o,$(NATIVE_OBJS))

.DEFAULT_GOAL := explain-call
.PHONY: explain-call test-explain-call
explain-call: $(EXPLAIN_BIN)

test-explain-call: $(EXPLAIN_BIN)
	sh $(EXPLAIN_DIR)/test.sh $(EXPLAIN_BIN)

$(EXPLAIN_OBJS): CPPFLAGS += $(NATIVE_CPPFLAGS)
$(EXPLAIN_OBJS): | $(GRAMMARS_READY)
$(EXPLAIN_BIN): $(EXPLAIN_OBJS) $(EXPLAIN_NATIVE_OBJS) $(GRAMMAR_LIB)
	@mkdir -p $(@D)
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) $(SQLITE_LIBS) -o $@

-include $(EXPLAIN_OBJS:.o=.d)
