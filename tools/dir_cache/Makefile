# Regression tests for the file system's directory-listing cache, the
# structure a searchpath probe is answered from.
#
# The class under test is compiled from framework/FileSystem.cpp itself,
# pulled out by the extract rule below, so the test can never drift from
# the source it is meant to cover.
NEO      = ../../neo
CXX     ?= c++
CC      ?= cc
CFLAGS  ?= -O2
CPPFLAGS += -I$(NEO) -I$(NEO)/sys/libretro/config -I$(NEO)/sys/libretro-common/include -Wall
CXXFLAGS += -std=gnu++11 -Wno-sign-compare

FS      = $(NEO)/framework/FileSystem.cpp
IDLIB   = $(NEO)/idlib/Str.o $(NEO)/idlib/containers/HashIndex.o $(NEO)/idlib/Heap.o

all: dentry_test regular_file_test split_test

# The real idDEntry, class and methods, taken from the engine source.
dentry_class.inc: $(FS)
	sed -n '/^class idDEntry : public idStrList {/,/^};/p' $(FS) > $@
	@test -s $@ || { echo "idDEntry not found in $(FS)"; rm -f $@; exit 1; }

dentry_impl.inc: $(FS)
	for m in 'bool idDEntry::Matches' 'void idDEntry::Init' 'int idDEntry::FindName' 'void idDEntry::Clear'; do \
		sed -n "/^$$m/,/^}/p" $(FS); \
	done > $@
	@grep -q 'idDEntry::FindName' $@ || { echo "idDEntry::FindName not found in $(FS)"; rm -f $@; exit 1; }

regular_file.inc: $(FS)
	sed -n '/^static bool FS_IsRegularFile/,/^}/p' $(FS) > $@
	@test -s $@ || { echo "FS_IsRegularFile not found in $(FS)"; rm -f $@; exit 1; }

dentry_test: dentry_test.cpp stubs.cpp dentry_class.inc dentry_impl.inc
	@test -f $(NEO)/idlib/Str.o || { echo "build the core first (make -C $(NEO))"; exit 1; }
	$(CXX) $(CFLAGS) $(CXXFLAGS) $(CPPFLAGS) -o $@ dentry_test.cpp stubs.cpp $(IDLIB) -lm

split.inc: $(FS)
	sed -n '/^static ID_INLINE bool FS_IsDirSeparator/,/^}/p;/^static const char \*FS_SplitPath/,/^}/p' $(FS) > $@
	@grep -q 'FS_SplitPath' $@ || { echo "FS_SplitPath not found in $(FS)"; rm -f $@; exit 1; }

split_test: split_test.cpp stubs.cpp split.inc
	@test -f $(NEO)/idlib/Str.o || { echo "build the core first (make -C $(NEO))"; exit 1; }
	$(CXX) $(CFLAGS) $(CXXFLAGS) $(CPPFLAGS) -o $@ split_test.cpp stubs.cpp $(IDLIB) -lm

regular_file_test: regular_file_test.cpp regular_file.inc
	$(CXX) $(CFLAGS) $(CXXFLAGS) $(CPPFLAGS) -o $@ regular_file_test.cpp

check: all
	./dentry_test
	./split_test
	./regular_file_test

clean:
	rm -f dentry_test split_test regular_file_test *.inc *.exe

.PHONY: all check clean
