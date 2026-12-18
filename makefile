# make          build the binary            build/sourcequery
# make unit     build the unit tests        build/tests/unit/native_test
# make smoke    build the smoke tests       build/tests/smoke/smoke_test (builds the binary too)
# make tests    build all of the tests
# make all      build the binary and all of the tests
# make install  install the sq command under PREFIX (default /usr/local)
#
# The first test build downloads GoogleTest into build/.

CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra
# Misuse of the standard library, such as dereferencing an empty std::optional,
# aborts with a diagnostic instead of silently reading garbage.
CPPFLAGS += -D_GLIBCXX_ASSERTIONS

BUILD := build
OBJ   := $(BUILD)/obj
BIN   := $(BUILD)/sourcequery
PREFIX ?= /usr/local
# Keep development and distribution links separate so an existing shared
# build cannot be reused for a portable install or archive.
PORTABLE_BIN := $(BUILD)/portable/sourcequery
PORTABLE ?= $(if $(filter Linux,$(shell uname -s)),1,0)

TERMINAL_OBJ := $(OBJ)/terminal/repl.o
ifneq ($(OS),Windows_NT)
EDITLINE_LIBS ?= -ledit
endif
NATIVE_OBJS := $(patsubst %.cpp,$(OBJ)/%.o,$(wildcard native/*.cpp))
NATIVE_TEST_OBJS := $(patsubst %.cpp,$(OBJ)/%.o,$(wildcard tests/unit/*_native_test.cpp))
TEST_OBJS := $(NATIVE_TEST_OBJS) $(OBJ)/tests/smoke/smoke_test.o
UNIT_TEST := $(BUILD)/tests/unit/native_test
SMOKE_TEST := $(BUILD)/tests/smoke/smoke_test

GTEST_VERSION := 1.17.0
GTEST_SHA256  := 65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c
GTEST_URL     := https://github.com/google/googletest/releases/download/v$(GTEST_VERSION)/googletest-$(GTEST_VERSION).tar.gz
GTEST_TARBALL := $(BUILD)/googletest-$(GTEST_VERSION).tar.gz
GTEST_DIR     := $(BUILD)/googletest-$(GTEST_VERSION)
GTEST_STAMP   := $(GTEST_DIR)/.extracted
GTEST_OBJS    := $(OBJ)/gtest/gtest-all.o $(OBJ)/gtest/gtest_main.o

.DEFAULT_GOAL := $(BIN)
.PHONY: all tests unit smoke install
.DELETE_ON_ERROR:
include utils/grammars.mk

all: $(BIN) tests
tests: unit smoke
unit: $(UNIT_TEST)
smoke: $(SMOKE_TEST)
install: $(if $(filter 1,$(PORTABLE)),$(PORTABLE_BIN),$(BIN))
	SOURCEQUERY_INSTALL_BINARY="$(abspath $<)" ./install.sh --prefix "$(PREFIX)" --destdir "$(DESTDIR)"

$(TERMINAL_OBJ): CPPFLAGS += -I. $(EDITLINE_CPPFLAGS)
$(BIN): LDLIBS += $(SQLITE_LIBS) $(EDITLINE_LIBS) -pthread
# Link the application libraries from archives, leaving glibc and its math
# library dynamic. Explicit .a names prevent fallback to a shared library.
$(PORTABLE_BIN): private LDLIBS += -static-libstdc++ -static-libgcc -L$(SQLITE_DIR) \
  -l:libsqlite3.a -l:libedit.a -l:libtinfo.a -l:libbsd.a -l:libmd.a -pthread -ldl -lm
$(BIN) $(PORTABLE_BIN): $(OBJ)/main.o $(TERMINAL_OBJ) $(NATIVE_OBJS) $(GRAMMAR_LIB)
	@mkdir -p $(@D)
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(NATIVE_OBJS) $(NATIVE_TEST_OBJS): CPPFLAGS += $(NATIVE_CPPFLAGS)
$(OBJ)/native/pack.o $(OBJ)/native/discovery.o: CXXFLAGS += -pthread
$(NATIVE_OBJS) $(NATIVE_TEST_OBJS): | $(GRAMMARS_READY)
$(UNIT_TEST): $(NATIVE_TEST_OBJS) $(NATIVE_OBJS) $(GTEST_OBJS) $(GRAMMAR_LIB)
$(UNIT_TEST): LDLIBS += $(SQLITE_LIBS)
# The smoke tests run the real binary, so building them builds it as well.
$(SMOKE_TEST): $(OBJ)/tests/smoke/smoke_test.o $(GTEST_OBJS) | $(BIN)
$(SMOKE_TEST): private LDLIBS += -lutil
$(UNIT_TEST) $(SMOKE_TEST):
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

-include $(OBJ)/main.d $(TERMINAL_OBJ:.o=.d) $(NATIVE_OBJS:.o=.d) $(TEST_OBJS:.o=.d)

# Compare navigation workflows on deterministic synthetic fixtures.
BENCHMARK := $(BUILD)/benchmarks/parameter_navigation
BENCHMARK_OBJ := $(OBJ)/benchmarks/parameter_navigation.o
$(BENCHMARK_OBJ): CPPFLAGS += $(NATIVE_CPPFLAGS)
$(BENCHMARK_OBJ): | $(GRAMMARS_READY)
$(BENCHMARK): $(BENCHMARK_OBJ) $(NATIVE_OBJS) $(GRAMMAR_LIB)
	@mkdir -p $(@D)
	$(CXX) $(LDFLAGS) -pthread $^ $(LDLIBS) $(SQLITE_LIBS) -o $@

.PHONY: benchmark
benchmark: $(BENCHMARK) $(BIN)
	$(BENCHMARK)
	bash benchmarks/repl_refresh.sh $(BIN) baseline
	bash benchmarks/repl_refresh.sh $(BIN) reload

-include $(BENCHMARK_OBJ:.o=.d)

include utils/python.mk
-include gui/gui.mk
