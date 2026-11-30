# Peachy (already C11 upstream) in the pure-C Makefile build. Replaces peachy/CMakeLists.txt for this tree;
# the CMake file is kept unchanged for reference. Same sources, flags, test doubles, test arguments and checks.
PJ = peachy
# PJ_TMP: scratch dir for the Peachy tests; set it to a native Linux folder when the tree sits on a WSL drvfs mount
# (drvfs ignores chmod, so the 0600-token check cannot pass there).
PJ_TMP ?= $(abspath $(PJB))/peachy-test-tmp
PJB = $(BUILD)/peachy
PJ_SRC = $(addprefix $(PJ)/src/,pj_base.c pj_json.c pj_sha256.c pj_audit.c pj_ring.c pj_allow.c pj_game.c pj_planner.c \
         pj_session.c pj_guard.c pj_install.c pj_platform_posix.c pj_platform_win.c)
PJ_WARN = -Wall -Wextra -Wshadow -Wno-unused-function -Werror -O2 -DNDEBUG -I$(PJ)/include -I$(PJ)/src $(EXTRA_CPPFLAGS)
PJ_STRICT = -std=c11 $(PJ_WARN)
PJ_LOOSE = -std=gnu11 $(PJ_WARN)
ifeq ($(EXE),.exe)
PJ_SO = $(PJB)/peachy.dll
PJ_DL = .dll
PJ_PLAT = -lbcrypt -ladvapi32
PJ_PIC =
else
PJ_SO = $(PJB)/libpeachy.so
PJ_DL = .so
PJ_PLAT = -lpthread -ldl
PJ_PIC = -fPIC
endif
PJ_OBJ = $(patsubst $(PJ)/src/%.c,$(PJB)/obj/%.o,$(PJ_SRC))
PJ_DLLOBJ = $(patsubst $(PJ)/src/%.c,$(PJB)/dllobj/%.o,$(PJ_SRC))
PJ_TESTS = json audit ring server game plan dll host pm8 guard install
PJ_BINS = $(PJ_SO) $(PJB)/peachy_host$(EXE) $(PJB)/peachy_host_unguarded_test$(EXE) $(PJB)/peachy_auditcheck$(EXE) \
          $(PJB)/peachy_fake_game$(EXE) $(PJB)/peachy_fuzz$(EXE) $(PJB)/peachy_checks$(EXE) \
          $(PJB)/$(if $(PJ_PIC),lib)peachy_test_pchie$(PJ_DL) $(PJB)/$(if $(PJ_PIC),lib)peachy_test_pchie_badabi$(PJ_DL) \
          $(PJB)/$(if $(PJ_PIC),lib)peachy_test_mjolnir$(PJ_DL) $(PJB)/$(if $(PJ_PIC),lib)peachy_test_marker$(PJ_DL) \
          $(foreach t,$(PJ_TESTS),$(PJB)/peachy_test_$(t)$(EXE))
PJ_LIBPFX = $(if $(PJ_PIC),lib)

$(PJB)/obj/%.o: $(PJ)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(PJ_STRICT) $(PJ_PIC) -c $< -o $@
$(PJB)/dllobj/%.o: $(PJ)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(PJ_STRICT) $(PJ_PIC) -fvisibility=hidden -DPEACHY_BUILDING_DLL=1 -c $< -o $@
$(PJB)/libpeachy_core.a: $(PJ_OBJ)
	$(AR) rcs $@ $^
$(PJ_SO): $(PJ_DLLOBJ)
	$(CC) -shared $^ $(PJ_PLAT) -o $@
$(PJB)/peachy_host$(EXE): $(PJ)/tools/peachy_host.c $(PJB)/libpeachy_core.a
	$(CC) $(PJ_LOOSE) $< $(PJB)/libpeachy_core.a $(EXTRA_LDFLAGS) $(PJ_PLAT) -o $@
$(PJB)/peachy_host_unguarded_test$(EXE): $(PJ)/tools/peachy_host.c $(PJB)/libpeachy_core.a
	$(CC) $(PJ_LOOSE) -DPEACHY_TEST_UNGUARDED=1 $< $(PJB)/libpeachy_core.a $(EXTRA_LDFLAGS) $(PJ_PLAT) -o $@
$(PJB)/peachy_auditcheck$(EXE): $(PJ)/tools/peachy_auditcheck.c $(PJB)/libpeachy_core.a
	$(CC) $(PJ_LOOSE) $< $(PJB)/libpeachy_core.a $(EXTRA_LDFLAGS) $(PJ_PLAT) -o $@
$(PJB)/peachy_checks$(EXE): $(PJ)/tools/peachy_checks.c
	$(CC) $(PJ_STRICT) $< $(EXTRA_LDFLAGS) -o $@
$(PJB)/peachy_fake_game$(EXE): $(PJ)/tests/doubles/fake_game.c $(PJB)/libpeachy_core.a
	$(CC) $(PJ_LOOSE) $< $(PJB)/libpeachy_core.a $(EXTRA_LDFLAGS) $(PJ_PLAT) -o $@
$(PJB)/peachy_fuzz$(EXE): $(PJ)/fuzz/peachy_fuzz.c $(PJB)/libpeachy_core.a
	$(CC) $(PJ_LOOSE) $< $(PJB)/libpeachy_core.a $(EXTRA_LDFLAGS) $(PJ_PLAT) -o $@
$(PJB)/$(PJ_LIBPFX)peachy_test_pchie$(PJ_DL): $(PJ)/tests/doubles/test_pchie.c
	$(CC) $(PJ_LOOSE) $(PJ_PIC) -shared $< $(PJ_PLAT) -o $@
$(PJB)/$(PJ_LIBPFX)peachy_test_pchie_badabi$(PJ_DL): $(PJ)/tests/doubles/test_pchie.c
	$(CC) $(PJ_LOOSE) $(PJ_PIC) -shared -DPEACHY_TEST_WRONG_ABI=1 $< $(PJ_PLAT) -o $@
$(PJB)/$(PJ_LIBPFX)peachy_test_mjolnir$(PJ_DL): $(PJ)/tests/doubles/test_mjolnir.c $(PJB)/libpeachy_core.a
	$(CC) $(PJ_LOOSE) $(PJ_PIC) -shared $< $(PJB)/libpeachy_core.a $(PJ_PLAT) -o $@
$(PJB)/$(PJ_LIBPFX)peachy_test_marker$(PJ_DL): $(PJ)/tests/doubles/test_marker.c
	$(CC) $(PJ_LOOSE) $(PJ_PIC) -shared '-DPEACHY_TEST_MARKER_PATH="$(PJ_TMP)/marker-loaded.txt"' $< -o $@
$(PJB)/peachy_test_%$(EXE): $(PJ)/tests/test_%.c $(PJ)/tests/pt.h $(PJB)/libpeachy_core.a
	$(CC) $(PJ_LOOSE) $< $(PJB)/libpeachy_core.a $(EXTRA_LDFLAGS) $(PJ_PLAT) -o $@

peachy: $(PJ_BINS)

PJT = $(abspath $(PJB))
peachy-test: peachy
	@mkdir -p $(PJ_TMP)
	$(PJB)/peachy_test_json $(PJ_TMP)
	$(PJB)/peachy_test_audit $(PJ_TMP)
	$(PJB)/peachy_test_ring $(PJ_TMP)
	$(PJB)/peachy_test_server $(PJ_TMP)
	$(PJB)/peachy_test_game $(PJ_TMP) $(PJT)/peachy_fake_game$(EXE)
	$(PJB)/peachy_test_plan $(PJ_TMP) $(PJT)/peachy_fake_game$(EXE) $(PJT)/$(PJ_LIBPFX)peachy_test_pchie$(PJ_DL) \
	  $(PJT)/$(PJ_LIBPFX)peachy_test_pchie_badabi$(PJ_DL) $(PJT)/$(PJ_LIBPFX)peachy_test_mjolnir$(PJ_DL)
	$(PJB)/peachy_test_dll $(PJ_TMP) $(abspath $(PJ_SO))
	$(PJB)/peachy_test_host $(PJ_TMP) $(PJT)/peachy_host_unguarded_test$(EXE) $(abspath $(PJ_SO)) \
	  $(PJT)/peachy_fake_game$(EXE) $(PJT)/peachy_auditcheck$(EXE) $(PJT)/peachy_host$(EXE) $(PJT)/$(PJ_LIBPFX)peachy_test_marker$(PJ_DL)
	$(PJB)/peachy_test_guard $(PJ_TMP)
	$(PJB)/peachy_test_install $(PJ_TMP)
	$(PJB)/peachy_test_pm8 $(PJ_TMP) $(abspath $(PJ))/configs
	$(PJB)/peachy_checks no-locks $(wildcard $(PJ)/src/*.c $(PJ)/src/*.h $(PJ)/include/*/*.h $(PJ)/include/*.h $(filter-out $(PJ)/tools/peachy_checks.c,$(wildcard $(PJ)/tools/*.c)))
	$(if $(PJ_PIC),nm -D --defined-only,$(subst gcc,objdump,$(CC)) -p) $(PJ_SO) | $(PJB)/peachy_checks exports
	$(PJB)/peachy_fuzz all 20000 1 $(PJ_TMP)
