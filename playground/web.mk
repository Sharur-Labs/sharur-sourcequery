# Invoked by playground/build.sh with a separate Emscripten object directory.
include makefile
WEB_ENGINE := $(BUILD)/engine.js
WEB_BRIDGE := $(OBJ)/playground/bridge.o
WEB_SQLITE := $(OBJ)/sqlite3.o

$(WEB_BRIDGE): CPPFLAGS += $(NATIVE_CPPFLAGS)
$(WEB_SQLITE): $(SQLITE_DIR)/sqlite3.c
	@mkdir -p $(@D)
	$(CC) -O2 -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_TEMP_STORE=3 -c $< -o $@

$(WEB_ENGINE): $(WEB_BRIDGE) $(NATIVE_OBJS) $(WEB_SQLITE) $(GRAMMAR_LIB)
	$(CXX) -O2 -fexceptions --no-entry -sMODULARIZE -sEXPORT_NAME=createSourcequery \
	  -sENVIRONMENT=worker -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=4194304 \
	  -sEXPORTED_RUNTIME_METHODS=ccall,FS -sSINGLE_FILE $^ -o $@

-include $(WEB_BRIDGE:.o=.d)

# The hosted version uses a same-origin worker and a separately compressed module.
$(BUILD)/hosted.js $(BUILD)/hosted.wasm &: $(WEB_BRIDGE) $(NATIVE_OBJS) $(WEB_SQLITE) $(GRAMMAR_LIB)
	$(CXX) -O2 -fexceptions --no-entry -sMODULARIZE -sEXPORT_NAME=createSourcequery \
	  -sENVIRONMENT=worker -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=4194304 \
	  -sEXPORTED_RUNTIME_METHODS=ccall,FS $^ -o $(BUILD)/hosted.js
