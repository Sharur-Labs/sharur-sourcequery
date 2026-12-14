# make          build the binary            build/sourcequery
# make unit     build the unit tests        build/tests/unit/{args,utils,native}_test
# make smoke    build the smoke tests       build/tests/smoke/smoke_test (builds the binary too)
# make tests    build all of the tests
# make all      build the binary and all of the tests
#
# The first test build downloads GoogleTest into build/.

CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra
# Misuse of the standard library, such as dereferencing an empty std::optional,
# aborts with a diagnostic instead of silently reading garbage.
CPPFLAGS += -D_GLIBCXX_ASSERTIONS

BUILD := build
OBJ   := $(BUILD)/obj
BIN   := $(BUILD)/sourcequery

SRC_OBJS   := $(patsubst %.cpp,$(OBJ)/%.o,$(wildcard *.cpp))
TEST_OBJS  := $(OBJ)/tests/unit/args_test.o $(OBJ)/tests/unit/utils_test.o \
              $(OBJ)/tests/smoke/smoke_test.o
UNIT_TESTS := $(BUILD)/tests/unit/args_test $(BUILD)/tests/unit/utils_test
NATIVE_OBJS := $(patsubst %.cpp,$(OBJ)/%.o,$(wildcard native/*.cpp))
NATIVE_TEST_OBJS := $(patsubst %.cpp,$(OBJ)/%.o,$(wildcard tests/unit/*_native_test.cpp))
TEST_OBJS += $(NATIVE_TEST_OBJS)
UNIT_TESTS += $(BUILD)/tests/unit/native_test
SMOKE_TEST := $(BUILD)/tests/smoke/smoke_test

GTEST_VERSION := 1.17.0
GTEST_SHA256  := 65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c
GTEST_URL     := https://github.com/google/googletest/releases/download/v$(GTEST_VERSION)/googletest-$(GTEST_VERSION).tar.gz
GTEST_TARBALL := $(BUILD)/googletest-$(GTEST_VERSION).tar.gz
GTEST_DIR     := $(BUILD)/googletest-$(GTEST_VERSION)
GTEST_STAMP   := $(GTEST_DIR)/.extracted
GTEST_OBJS    := $(OBJ)/gtest/gtest-all.o $(OBJ)/gtest/gtest_main.o

.DEFAULT_GOAL := $(BIN)
.PHONY: all tests unit smoke
.DELETE_ON_ERROR:
include utils/grammars.mk

all: $(BIN) tests
tests: unit smoke
unit: $(UNIT_TESTS)
smoke: $(SMOKE_TEST)

$(BIN): LDLIBS += $(SQLITE_LIBS)
$(BIN): $(SRC_OBJS) $(NATIVE_OBJS) $(GRAMMAR_LIB)
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(BUILD)/tests/unit/args_test: $(OBJ)/tests/unit/args_test.o $(OBJ)/args.o $(GTEST_OBJS)
$(BUILD)/tests/unit/utils_test: $(OBJ)/tests/unit/utils_test.o $(OBJ)/utils.o $(OBJ)/scf.o $(GTEST_OBJS)
$(NATIVE_OBJS) $(NATIVE_TEST_OBJS): CPPFLAGS += $(NATIVE_CPPFLAGS)
$(NATIVE_OBJS) $(NATIVE_TEST_OBJS): | $(GRAMMARS_READY)
$(BUILD)/tests/unit/native_test: $(NATIVE_TEST_OBJS) $(NATIVE_OBJS) $(GTEST_OBJS) $(GRAMMAR_LIB)
$(BUILD)/tests/unit/native_test: LDLIBS += $(SQLITE_LIBS)
# The smoke tests run the real binary, so building them builds it as well.
$(SMOKE_TEST): $(OBJ)/tests/smoke/smoke_test.o $(GTEST_OBJS) | $(BIN)
$(UNIT_TESTS) $(SMOKE_TEST):
	@mkdir -p $(@D)
	$(CXX) $(LDFLAGS) -pthread $^ $(LDLIBS) -o $@

$(OBJ)/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(TEST_OBJS): CPPFLAGS += -I. -isystem $(GTEST_DIR)/googletest/include
$(TEST_OBJS): | $(GTEST_STAMP)
$(OBJ)/tests/smoke/smoke_test.o: CPPFLAGS += -DSOURCEQUERY_BIN='"$(abspath $(BIN))"'

$(GTEST_OBJS): $(OBJ)/gtest/%.o: $(GTEST_STAMP)
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -isystem $(GTEST_DIR)/googletest/include \
	  -I$(GTEST_DIR)/googletest -c $(GTEST_DIR)/googletest/src/$*.cc -o $@

$(GTEST_STAMP): $(GTEST_TARBALL)
	tar -xzf $< -C $(BUILD)
	touch $@

$(GTEST_TARBALL):
	@mkdir -p $(@D)
	curl -fsSL -o $@ $(GTEST_URL)
	echo '$(GTEST_SHA256)  $@' | sha256sum --check --quiet -

-include $(SRC_OBJS:.o=.d) $(NATIVE_OBJS:.o=.d) $(TEST_OBJS:.o=.d)

# Optional post-v0.1 native desktop client. The CLI has no Qt dependency.
GUI_OBJS := $(patsubst %.cpp,$(OBJ)/%.o,$(wildcard gui/*.cpp))
QT_MODULES := Qt6Widgets Qt6Concurrent
.PHONY: gui
gui: $(BUILD)/sourcequery-gui
$(GUI_OBJS): CPPFLAGS += $(NATIVE_CPPFLAGS) $(shell pkg-config --cflags $(QT_MODULES))
$(GUI_OBJS): CXXFLAGS += -fPIC
$(BUILD)/sourcequery-gui: $(GUI_OBJS) $(NATIVE_OBJS) $(GRAMMAR_LIB)
	$(CXX) $(LDFLAGS) -pthread $^ $(LDLIBS) $(SQLITE_LIBS) $(shell pkg-config --libs $(QT_MODULES)) -o $@
-include $(GUI_OBJS:.o=.d)

GUI_TEST_OBJ := $(OBJ)/tests/gui/backend_test.o
$(GUI_TEST_OBJ): CPPFLAGS += -Igui $(shell pkg-config --cflags $(QT_MODULES))
$(GUI_TEST_OBJ): CXXFLAGS += -fPIC -UNDEBUG
$(BUILD)/tests/gui/backend_test: $(GUI_TEST_OBJ) $(OBJ)/gui/backend.o $(NATIVE_OBJS) $(GRAMMAR_LIB)
	@mkdir -p $(@D)
	$(CXX) $(LDFLAGS) -pthread $^ $(LDLIBS) $(SQLITE_LIBS) $(shell pkg-config --libs $(QT_MODULES)) -o $@
.PHONY: gui-test
gui-test: $(BUILD)/tests/gui/backend_test
	$<
-include $(GUI_TEST_OBJ:.o=.d)
