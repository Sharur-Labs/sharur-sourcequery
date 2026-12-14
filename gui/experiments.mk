# Optional tests for the experiment panel. Run from the repository root.
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra
EXPERIMENT_TEST := build/tests/gui/experiments_test
EXPERIMENT_QT := Qt6Widgets Qt6Test

.PHONY: gui-experiments-test
gui-experiments-test: $(EXPERIMENT_TEST)
	QT_QPA_PLATFORM=offscreen $< $(if $(EXPERIMENT_INSTALL),"$(EXPERIMENT_INSTALL)")

$(EXPERIMENT_TEST): gui/experiments.cpp gui/experiments.hpp tests/gui/experiments_test.cpp
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) -Igui $(CXXFLAGS) -fPIC $(shell pkg-config --cflags $(EXPERIMENT_QT)) \
	  $(filter %.cpp,$^) $(LDFLAGS) $(LDLIBS) $(shell pkg-config --libs $(EXPERIMENT_QT)) -o $@
