# Invoke after the root makefile to reuse the normal desktop and native objects.
DESKTOP_SCALE := $(BUILD)/benchmarks/desktop_scale
DESKTOP_SCALE_OBJ := $(OBJ)/benchmarks/desktop_scale.o
$(DESKTOP_SCALE_OBJ): CPPFLAGS += -Igui $(NATIVE_CPPFLAGS) $(shell pkg-config --cflags $(QT_MODULES))
$(DESKTOP_SCALE_OBJ): CXXFLAGS += -fPIC
$(DESKTOP_SCALE_OBJ): | $(GRAMMARS_READY)
$(DESKTOP_SCALE): $(DESKTOP_SCALE_OBJ) $(filter-out $(OBJ)/gui/main.o,$(GUI_OBJS)) $(OBJ)/gui/fonts.o $(NATIVE_OBJS) $(GRAMMAR_LIB)
	@mkdir -p $(@D)
	$(CXX) $(LDFLAGS) -pthread $^ $(LDLIBS) $(SQLITE_LIBS) $(shell pkg-config --libs $(QT_MODULES)) -o $@

.PHONY: desktop-scale
desktop-scale: $(DESKTOP_SCALE)
-include $(DESKTOP_SCALE_OBJ:.o=.d)
