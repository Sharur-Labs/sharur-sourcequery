# Optional native desktop client. The CLI has no Qt dependency.
GUI_OBJS := $(patsubst %.cpp,$(OBJ)/%.o,$(wildcard gui/*.cpp))
QT_MODULES := Qt6Widgets
.PHONY: gui
gui: $(BUILD)/sourcequery-gui
$(GUI_OBJS): CPPFLAGS += $(NATIVE_CPPFLAGS) $(shell pkg-config --cflags $(QT_MODULES))
$(GUI_OBJS): CXXFLAGS += -fPIC
$(GUI_OBJS): | $(GRAMMARS_READY)
$(BUILD)/sourcequery-gui: $(GUI_OBJS) $(OBJ)/gui/fonts.o $(NATIVE_OBJS) $(GRAMMAR_LIB)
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

# Embed the licensed fonts so the desktop application can run offline.
QT_RCC ?= $(shell pkg-config --variable=libexecdir Qt6Core)/rcc
$(OBJ)/gui/fonts.cpp: gui/fonts.qrc $(wildcard gui/fonts/*)
	@mkdir -p $(@D)
	$(QT_RCC) -name sharur_fonts -no-compress $< -o $@
$(OBJ)/gui/fonts.o: $(OBJ)/gui/fonts.cpp
	$(CXX) $(CXXFLAGS) -fPIC -c $< -o $@

WINDOW_TEST_OBJ := $(OBJ)/tests/gui/window_test.o
$(WINDOW_TEST_OBJ): CPPFLAGS += -Igui $(shell pkg-config --cflags $(QT_MODULES) Qt6Test)
$(WINDOW_TEST_OBJ): CXXFLAGS += -fPIC
$(BUILD)/tests/gui/window_test: $(WINDOW_TEST_OBJ) $(filter-out $(OBJ)/gui/main.o,$(GUI_OBJS)) $(OBJ)/gui/fonts.o $(NATIVE_OBJS) $(GRAMMAR_LIB)
	@mkdir -p $(@D)
	$(CXX) $(LDFLAGS) -pthread $^ $(LDLIBS) $(SQLITE_LIBS) $(shell pkg-config --libs $(QT_MODULES) Qt6Test) -o $@
.PHONY: gui-window-test
gui-window-test: $(BUILD)/tests/gui/window_test $(BIN)
	QT_QPA_PLATFORM=offscreen $< $(abspath $(BIN))
gui-test: gui-window-test
-include $(WINDOW_TEST_OBJ:.o=.d)

# Repository navigation runs against the same backend as the desktop.
REPOSITORY_TESTS := $(addprefix $(BUILD)/tests/gui/,repository_test graph_test refresh_test map_scene_test)
REPOSITORY_TEST_OBJS := $(patsubst $(BUILD)/%,$(OBJ)/%.o,$(REPOSITORY_TESTS))
$(REPOSITORY_TEST_OBJS): CPPFLAGS += -Igui $(NATIVE_CPPFLAGS) $(shell pkg-config --cflags $(QT_MODULES) Qt6Test)
$(REPOSITORY_TEST_OBJS): CXXFLAGS += -fPIC -UNDEBUG
$(REPOSITORY_TESTS): $(BUILD)/tests/gui/%: $(OBJ)/tests/gui/%.o $(OBJ)/gui/backend.o $(OBJ)/gui/repository_explorer.o $(OBJ)/gui/call_graph.o $(OBJ)/gui/map_scene.o $(OBJ)/gui/refresh_selection.o $(NATIVE_OBJS) $(GRAMMAR_LIB)
	@mkdir -p $(@D)
	$(CXX) $(LDFLAGS) -pthread $^ $(LDLIBS) $(SQLITE_LIBS) $(shell pkg-config --libs $(QT_MODULES) Qt6Test) -o $@
.PHONY: gui-repository-test
gui-repository-test: $(REPOSITORY_TESTS)
	@set -e; for test in $^; do QT_QPA_PLATFORM=offscreen "$$test"; done
gui-test: gui-repository-test
-include $(REPOSITORY_TEST_OBJS:.o=.d)
