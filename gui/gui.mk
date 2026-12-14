# Optional post-v0.1 native desktop client. The CLI has no Qt dependency.
GUI_OBJS := $(patsubst %.cpp,$(OBJ)/%.o,$(wildcard gui/*.cpp))
QT_MODULES := Qt6Widgets Qt6Concurrent
.PHONY: gui
gui: $(BUILD)/sourcequery-gui
$(GUI_OBJS): CPPFLAGS += $(NATIVE_CPPFLAGS) $(shell pkg-config --cflags $(QT_MODULES))
$(GUI_OBJS): CXXFLAGS += -fPIC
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
