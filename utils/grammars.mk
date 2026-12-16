# Tree-sitter ships generated C sources. Build them separately from our C++.
DEPS := $(BUILD)/deps
GRAMMARS_READY := $(DEPS)/.grammars
GRAMMAR_LIB := $(OBJ)/deps/libgrammars.a
NATIVE_CPPFLAGS := -Inative -isystem $(DEPS)/tree-sitter/lib/include
# Non-system SQLite installations may supply a prefix with sqlite3.h and libsqlite3.
SQLITE_DIR ?= build/deps/sqlite
NATIVE_CPPFLAGS += -isystem $(SQLITE_DIR)
SQLITE_LIBS := -L$(SQLITE_DIR) -lsqlite3

$(GRAMMARS_READY): utils/fetch_grammars.sh utils/grammars.lock
	utils/fetch_grammars.sh $(DEPS)
	touch $@

# $1 is the object name, $2 the grammar directory, $3 an optional scanner.
define grammar
GRAMMAR_OBJS += $(OBJ)/deps/$(1)-parser.o $(if $(3),$(OBJ)/deps/$(1)-scanner.o)
$(OBJ)/deps/$(1)-%.o: $(GRAMMARS_READY)
	@mkdir -p $$(@D)
	$$(CC) $$(CFLAGS) -std=gnu11 -O2 -I$(DEPS)/tree-sitter-$(2)/src -c $(DEPS)/tree-sitter-$(2)/src/$$*.c -o $$@
endef
$(eval $(call grammar,c,c))
$(eval $(call grammar,cpp,cpp,scanner))
$(eval $(call grammar,csharp,c-sharp,scanner))
$(eval $(call grammar,go,go))
$(eval $(call grammar,java,java))
$(eval $(call grammar,rust,rust,scanner))
$(eval $(call grammar,ruby,ruby,scanner))
$(eval $(call grammar,python,python,scanner))
$(eval $(call grammar,javascript,javascript,scanner))
$(eval $(call grammar,typescript,typescript/typescript,scanner))
$(eval $(call grammar,tsx,typescript/tsx,scanner))

$(OBJ)/deps/runtime.o: $(GRAMMARS_READY)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -O2 -I$(DEPS)/tree-sitter/lib/include -I$(DEPS)/tree-sitter/lib/src -c $(DEPS)/tree-sitter/lib/src/lib.c -o $@

$(GRAMMAR_LIB): $(OBJ)/deps/runtime.o $(GRAMMAR_OBJS)
	$(AR) rcs $@ $^

.PHONY: native-deps
native-deps: $(GRAMMAR_LIB)
