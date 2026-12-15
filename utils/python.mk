# Use separate position-independent objects for each Python ABI.
PYTHON ?= python3

ifneq ($(filter python python-library python-extension,$(MAKECMDGOALS)),)
PYTHON_ABI := $(shell $(PYTHON) -c 'import sysconfig; print(sysconfig.get_config_var("SOABI"))')
PYTHON_MODULE := _native_index$(shell $(PYTHON) -c 'import sysconfig; print(sysconfig.get_config_var("EXT_SUFFIX"))')
PYTHON_BUILD := $(BUILD)/python/$(PYTHON_ABI)

.PHONY: python python-library python-extension
python: python-library
	cp $(PYTHON_BUILD)/$(PYTHON_MODULE) python/sourcequery/$(PYTHON_MODULE)

python-library: | $(GRAMMARS_READY)
	$(MAKE) BUILD='$(PYTHON_BUILD)' DEPS='$(DEPS)' python-extension

PYTHON_OBJ := $(OBJ)/bindings/module.o
PYTHON_CPPFLAGS := $(shell $(PYTHON) -c 'import shlex, sysconfig; print(" ".join("-I" + shlex.quote(path) for path in sorted({sysconfig.get_path("include"), sysconfig.get_path("platinclude")})))')
ifeq ($(shell uname -s),Darwin)
PYTHON_LDFLAGS := -bundle -undefined dynamic_lookup
else
PYTHON_LDFLAGS := -shared
endif

python-extension: $(BUILD)/$(PYTHON_MODULE)
$(BUILD)/$(PYTHON_MODULE): override CXXFLAGS += -fPIC
$(BUILD)/$(PYTHON_MODULE): override CFLAGS += -fPIC
$(BUILD)/$(PYTHON_MODULE): $(PYTHON_OBJ) $(NATIVE_OBJS) $(GRAMMAR_LIB)
	$(CXX) $(LDFLAGS) $(PYTHON_LDFLAGS) -pthread $^ $(LDLIBS) $(SQLITE_LIBS) -o $@

$(PYTHON_OBJ): CPPFLAGS += -I. $(PYTHON_CPPFLAGS)
-include $(PYTHON_OBJ:.o=.d)
endif
