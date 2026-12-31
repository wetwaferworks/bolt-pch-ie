CC = gcc
AR = ar
BUILD ?= build
MJ_HEMI ?= $(abspath build-mjolnir/mj_hemi)
# The 7227c05 C++ tree (only the visnav extract check reads it).
ORIG_SRC ?= src-orig
CPPFLAGS = -Iinclude -Isrc/ternary -Ithird_party/monocypher $(EXTRA_CPPFLAGS)
# The build directory carries one generated header (pchie_build_id.h, P1 build identity).
CPPFLAGS += -I$(BUILD)
# Windows stat and file offsets are 32-bit unless large-file support is requested;
# a model or journal over 2 GiB otherwise looks missing.
ifneq ($(OS),)
CPPFLAGS += -D_FILE_OFFSET_BITS=64
endif
OPENMP ?= 0
CFLAGS = -std=c11 -Wall -Wextra -Werror -O2 -ffp-contract=off -fno-fast-math
# Deterministic math: no libm builtins contracted or swapped, no x87 excess precision. pc_math is bit-identical
# across platforms. -mfpmath=sse -msse2 only applies to an x86 target (detected from the compiler triple).
CFLAGS += -fno-builtin
ifneq (,$(findstring x86_64,$(shell $(CC) -dumpmachine)))
CFLAGS += -mfpmath=sse -msse2
endif
ifeq ($(OPENMP),1)
CFLAGS += -fopenmp
endif
LDLIBS = -lm -lpthread $(LDLIBS_EXTRA)
CUDA ?= 0
NVCC ?= /tmp/pc2/cuda13/bin/nvcc
CUDA_ARCH ?= -gencode arch=compute_86,code=sm_86 -gencode arch=compute_89,code=sm_89 -gencode arch=compute_86,code=compute_86
NVCCFLAGS = -O2 -fmad=false -prec-div=true -prec-sqrt=true -ftz=false -Xcompiler -ffp-contract=off -Iinclude $(CUDA_ARCH)
SRC = $(wildcard src/*.c src/ternary/*.c src/runtime/*.c src/ternary_core/*.c src/core/*.c src/harness/*.c src/research/*.c src/rl/*.c src/auth/*.c src/anchor/*.c src/neml/*.c src/maze/*.c src/trace/*.c src/vision/*.c)
# P2: vendored Monocypher 4.0.2 (Ed25519 for receipts; third_party/monocypher/UPSTREAM.md).
SRC += third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c
# Optional CUDA lives in accel/. CUDA=0 (default) never lists an accel path, so `rm -r accel`
# leaves the core build and thread-gate unchanged. CUDA=1 is compile-only on this box (no GPU).
ifeq ($(CUDA),1)
CUDA_OBJ = $(BUILD)/accel/cuda/pchie_g4_cuda.o $(BUILD)/accel/cuda/pchie_ternary_convert_cuda.o
SRC := $(filter-out src/ternary/pchie_ternary_convert_nocuda.c src/runtime/g4_cuda_stub.c,$(SRC))
SRC += accel/cuda/pchie_ternary_cuda_busy.c accel/cuda/g4_cuda_backend.c
CUDA_HOME ?= $(abspath $(dir $(NVCC))..)
LDLIBS += -L$(CUDA_HOME)/lib64 -L$(CUDA_HOME)/lib -lcudart_static -lstdc++ -ldl -lrt  # nvcc host stubs need the C++ runtime (guards, personality)
endif
OBJ = $(patsubst %.c,$(BUILD)/%.o,$(SRC)) $(CUDA_OBJ)
TOOLS = pchie_generate_c pchie_cuda_gate_c pchie_hemispheres_synthetic make_g4_fixture pchie_hemispheres_c make_synthetic pchie_ternary_convert pchie_ternary_pack pchie_write_l6_stubs pchie_visnav_extract pc_math_proof pchie_tesla_watcher pchie_anchor pchie_ternary_measure pchie_neml pchie_plug_server pchie_research_tool pchie_pet pchie_playground pchie_manifest_check pchie_receipt pchie_verify
.PHONY: all test clean windows scan fuzz-smoke mcp-test g4-fidelity-test visnav-oracle-test
TESTS = cuda_lane_emu g4_dump g4_fidelity hemi_set_fuzz ternary_manifest_fuzz test_hemispheres parity_hemi_dump test_e2e
CORE_TESTS = test_ternary test_ternary_research test_det_math test_pc_math test_kernels test_crypto_util test_ratchet_chain test_hash_chain test_threadpool test_cuda_limits test_search_rules test_strict_standin_gate test_pch_gate test_join_order test_htn_domain test_htn_planner test_rl_flags test_minijson_limits test_gguf_types test_spine test_harness_eval test_research test_trace_grader test_stageb_door test_rl_contract test_rl_run_compare test_neml test_visnav_pure test_rl_l1l2 test_interleave_vision test_metacognate test_interleave_text test_pillars test_nq2_stream test_feed_pack test_state_table test_u8_seat_guard test_glimmer_argv test_pet_verify_cache test_glimmer_kv_reused test_pet_session test_pet_engine_setup test_pet_modes test_pet_emotion_probe test_speaker_tag test_reflect test_dream test_dream_provenance test_body test_event_ledger test_kv_ownership test_run_manifest test_receipt test_chain_restore test_kv_fault_injection test_anchor_recovery test_c1_integration test_c1_refinements test_review_fixes test_modules test_engine_cache test_ternary_convert test_anchor_lock_release
TESTS += $(CORE_TESTS) test_mcp_stdio test_tesla_stream test_anchor_unit test_anchor_verifier
# PCHIE audit fixes round regression fixtures (audit/PCHIE-AUDIT-FINDINGS-REGISTER.md):
# one fixture per fixed finding or tight cluster, each failing on the unmodified
# code and passing after its fix. Run by the fix-test target below.
FIX_TESTS = test_fix_anchor_d006 test_fix_anchor_e001 test_fix_anchor_e003 test_fix_anchor_e004 test_fix_anchor_e006 test_fix_anchor_e008 test_fix_anchor_e011 test_fix_anchor_e014 test_fix_core_a007 test_fix_core_a008 test_fix_core_a009 test_fix_core_a010 test_fix_core_c003 test_fix_core_c005 test_fix_err_null test_fix_join_deposit test_fix_join_dispatcher test_fix_kv_a001 test_fix_kv_a002 test_fix_kv_a003 test_fix_kv_a004 test_fix_kv_a005 test_fix_kv_a006 test_fix_kv_a011 test_fix_kv_b003 test_fix_lifecycle_c004 test_fix_lifecycle_d006 test_fix_lifecycle_e005 test_fix_lifecycle_e006 test_fix_lifecycle_e009 test_fix_n001_nemo test_fix_anchor_gz001 test_fix_gz002_current
TESTS += $(FIX_TESTS)
# Tests that load the tiny Gemma4 fixture (PCHIE_MODEL); their output must equal the C++ test's on the same file.
MODEL_TESTS = test_mcts_search test_rollouts_at test_pch_stack test_ncm_candidate test_ncm_join test_maze test_mirror_sim test_gauntlet test_injection test_budget test_scaled_pit_maze test_trace_curriculum test_retry test_maze_rl
TESTS += $(MODEL_TESTS)
all: $(addprefix $(BUILD)/,$(TOOLS)) $(addprefix $(BUILD)/,$(TESTS)) $(BUILD)/pchie_c$(EXE) peachy
$(BUILD)/libpchie_c.a: $(OBJ)
	$(AR) rcs $@ $^
# P1 build identity (docs/Run-Manifest-Schema-v1.md, Section 5): the tree hash is the
# SHA-256 of the sorted per-file SHA-256 lines over the source tree that produced the
# binaries; commit and dirty state come from git when available. The header is only
# replaced when its content changes, so an unchanged tree does not cascade rebuilds.
# Fix run 2026-12-22 (review finding H1): the header's prerequisites must cover the
# recipe's FULL input set. The old rule named only $(SRC), include/pchie_c/*.h and the
# Makefile, so an edit confined to tests/, tools/, include/pchie/**, src/**/*.h,
# src/mcp/mcp_stdio.c or third_party/**/*.h changed the true recipe hash without ever
# regenerating the header, and the register recorded the stale value as the build's
# identity (C1 and C1-R both). The cmp guard below still prevents cascade rebuilds
# when the regenerated content is unchanged.
TREE_HASH_INPUTS := $(shell find include src tests tools third_party -type f \( -name '*.c' -o -name '*.h' \) 2>/dev/null) Makefile
# GZ-003 (Gizmo's Christmas audit, High for provenance): the header rule's
# prerequisites were source timestamps only, so a configuration change that
# touches no source file (his repro: request the header with OPENMP flipped)
# left make answering "up to date" with a stale recorded identity, and no
# object was invalidated either. Fix: a configuration fingerprint stamp.
# The stamp's content covers the compiler identity, the fully expanded
# CFLAGS and CPPFLAGS, OPENMP, CUDA and the git commit. Its recipe always
# runs (FORCE prerequisite) but replaces the stamp only when the content
# changes (the same cmp guard the header rule uses), so an unchanged
# configuration never touches the stamp's mtime and rebuilds nothing, while
# a changed configuration regenerates the header and rebuilds every object.
.PHONY: FORCE
FORCE:
$(BUILD)/pchie_config.stamp: FORCE
	@mkdir -p $(BUILD)
	@{ printf 'CC=%s\n' '$(CC)'; \
	  printf 'COMPILER=%s\n' "$$($(CC) --version 2>/dev/null | head -n 1)"; \
	  printf 'CFLAGS=%s\n' '$(CFLAGS)'; \
	  printf 'CPPFLAGS=%s\n' '$(subst -I$(BUILD),-I<build>,$(CPPFLAGS))'; \
	  printf 'OPENMP=%s\n' '$(OPENMP)'; \
	  printf 'CUDA=%s\n' '$(CUDA)'; \
	  printf 'COMMIT=%s\n' "$$(git rev-parse HEAD 2>/dev/null || echo unknown)"; \
	 } > $@.tmp
	@cmp -s $@.tmp $@ 2>/dev/null || mv $@.tmp $@; rm -f $@.tmp
$(OBJ): $(BUILD)/pchie_config.stamp
$(BUILD)/pchie_build_id.h: $(TREE_HASH_INPUTS) $(BUILD)/pchie_config.stamp
	@mkdir -p $(BUILD)
	@{ printf '%s\n' '/* generated by the Makefile: build identity for the P1 run manifest. Not source; do not edit. */'; \
	  printf '#define PCHIE_BUILD_TREE_SHA256_HEX "%s"\n' "$$( { find include src tests tools third_party -type f \( -name '*.c' -o -name '*.h' \) -print; echo Makefile; } | LC_ALL=C sort | xargs sha256sum | sha256sum | cut -c1-64 )"; \
	  printf '#define PCHIE_BUILD_COMMIT_STR "%s"\n' "$$( git rev-parse HEAD 2>/dev/null || echo unknown )"; \
	  printf '#define PCHIE_BUILD_DIRTY_INT %s\n' "$$( if git status --porcelain 2>/dev/null | grep -q .; then echo 1; else echo 0; fi )"; \
	  printf '#define PCHIE_BUILD_COMPILER_STR "%s"\n' "$$( $(CC) --version 2>/dev/null | head -n 1 | sed 's/[\\"]/\\&/g' )"; \
	  printf '#define PCHIE_BUILD_FLAGS_STR "%s"\n' "$(CFLAGS) $(subst -I$(BUILD),-I<build>,$(CPPFLAGS))"; \
	 } > $@.tmp
	@cmp -s $@.tmp $@ 2>/dev/null || mv $@.tmp $@; rm -f $@.tmp
$(BUILD)/src/core/run_manifest.o: $(BUILD)/pchie_build_id.h
$(BUILD)/accel/cuda/pchie_g4_cuda.o: accel/cuda/pchie_g4_cuda.cu include/pchie_c/g4_kernels.h include/pchie_c/g4_cuda_ops.h
	@mkdir -p $(dir $@)
	$(NVCC) $(NVCCFLAGS) -c $< -o $@
$(BUILD)/accel/cuda/pchie_ternary_convert_cuda.o: accel/cuda/pchie_ternary_convert_cuda.cu include/pchie/pchie_ternary_convert.h
	@mkdir -p $(dir $@)
	$(NVCC) $(NVCCFLAGS) -Isrc/ternary -c $< -o $@
$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@
# Header dependencies: a changed struct layout must rebuild every object that includes it.
-include $(OBJ:.o=.d)
$(BUILD)/%: tools/%.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
$(BUILD)/test_hemispheres: tests/test_hemispheres.c tests/test_util.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_hemispheres.c tests/test_util.c $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
$(BUILD)/parity_hemi_dump: tests/parity_hemi_dump.c tests/test_util.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/parity_hemi_dump.c tests/test_util.c $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
test: all fuzz-smoke g4-test lane-test hemi-g4-test peachy-test core-test visnav-oracle-test fix-test mcp-test model-test thread-gate
	$(BUILD)/test_hemispheres $(abspath $(BUILD)/test_hemispheres)
	$(BUILD)/parity_hemi_dump > $(BUILD)/hemi_dump.txt
	cd $(BUILD) && sha256sum -c $(CURDIR)/tests/golden/hemi_dump.sha256
	if [ "$(MJ_HEMI)" = none ]; then echo "test_e2e SKIPPED (MJ_HEMI=none: no mj_hemi gate available)"; else $(BUILD)/test_e2e $(abspath $(BUILD)/pchie_hemispheres_synthetic) $(abspath $(BUILD)/make_synthetic) $(MJ_HEMI); fi
windows:
	@mkdir -p build-win
	cd win && x86_64-w64-mingw32-windres utf8.rc -O coff -o ../build-win/utf8_res.o
	$(MAKE) CC=x86_64-w64-mingw32-gcc AR=x86_64-w64-mingw32-ar BUILD=build-win EXTRA_CPPFLAGS=-D__USE_MINGW_ANSI_STDIO=1 EXTRA_LDFLAGS="-static $(abspath build-win/utf8_res.o)" EXE=.exe LDLIBS_EXTRA="-lshell32 -lbcrypt" all
scan: $(BUILD)/src/mcp/mcp_stdio.o
	@! nm -u $(OBJ) $(BUILD)/src/mcp/mcp_stdio.o | grep -E 'pthread_mutex|pthread_cond|sem_(init|wait|post|timedwait|trywait|destroy)'
	@! find include src tests tools fuzz -type f | grep -Ei '\.(py|cpp|cc|cxx|hpp|cu|cuh)$$'
	@if [ -d accel ]; then ! find accel -type f | grep -Ei '\.(py|cpp|cc|cxx|hpp)$$'; fi
	@if [ -d accel ]; then ! grep -REn 'pthread_mutex|pthread_cond|sem_(init|wait|post|timedwait|trywait|destroy)|std::mutex' accel; fi
$(filter-out $(BUILD)/test_kv_ownership $(BUILD)/test_kv_fault_injection $(BUILD)/test_fix_kv_a004,$(addprefix $(BUILD)/,$(CORE_TESTS) $(MODEL_TESTS) $(FIX_TESTS) test_tesla_stream test_anchor_unit test_anchor_verifier)): $(BUILD)/%: tests/%.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
# The A-004 fixture injects allocation failure through a wrapped realloc (same kit as test_kv_ownership).
$(BUILD)/test_fix_kv_a004: tests/test_fix_kv_a004.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(BUILD)/libpchie_c.a -Wl,--wrap=realloc $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
# The T1 ownership suite injects allocation failure through a wrapped realloc (Gadget's kit).
$(BUILD)/test_kv_ownership: tests/test_kv_ownership.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(BUILD)/libpchie_c.a -Wl,--wrap=realloc $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
# The C1 fault-injection suite (T1-A03) wraps malloc as well as realloc: it fails the Nth
# allocation inside each ownership operation and asserts failure atomicity at every ordinal.
$(BUILD)/test_kv_fault_injection: tests/test_kv_fault_injection.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(BUILD)/libpchie_c.a -Wl,--wrap=malloc,--wrap=realloc $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
fix-test: $(addprefix $(BUILD)/,$(FIX_TESTS))
	@for t in $(FIX_TESTS); do $(BUILD)/$$t > $(BUILD)/$$t.log 2>&1 || { cat $(BUILD)/$$t.log; echo "$$t FAILED"; exit 1; }; tail -n 1 $(BUILD)/$$t.log; done

# LOW-EXTRACT: the visnav extract step used to run inside core-test and
# hard-stopped it on the absent src-orig C++ source (WF-06). It now lives in
# the visnav-oracle-test target below, which reports the external-oracle gap
# explicitly on every run; core-test keeps the in-tree half of the check
# (test_visnav_pure against its golden stdout), which needs no external source.
core-test: $(addprefix $(BUILD)/,$(CORE_TESTS)) $(BUILD)/test_tesla_stream $(BUILD)/pchie_tesla_watcher$(EXE) $(BUILD)/test_anchor_unit $(BUILD)/test_anchor_verifier $(BUILD)/pchie_anchor$(EXE) $(BUILD)/pchie_ternary_measure$(EXE) $(BUILD)/pchie_neml$(EXE) $(BUILD)/pchie_plug_server$(EXE) $(BUILD)/pchie_research_tool$(EXE)
	@for t in $(CORE_TESTS); do a=""; if [ "$$t" = test_research ]; then mkdir -p $(BUILD)/core-research; a="--dir $(BUILD)/core-research"; fi; $(BUILD)/$$t $$a > $(BUILD)/$$t.log 2>&1 || { cat $(BUILD)/$$t.log; echo "$$t FAILED"; exit 1; }; tail -n 1 $(BUILD)/$$t.log; done
	@$(BUILD)/test_tesla_stream --watcher $(BUILD)/pchie_tesla_watcher$(EXE) > $(BUILD)/test_tesla_stream.log 2>&1 || { cat $(BUILD)/test_tesla_stream.log; echo "test_tesla_stream FAILED"; exit 1; }; tail -n 1 $(BUILD)/test_tesla_stream.log
	@$(BUILD)/test_anchor_unit > $(BUILD)/test_anchor_unit.log 2>&1 || { cat $(BUILD)/test_anchor_unit.log; echo "test_anchor_unit FAILED"; exit 1; }; tail -n 1 $(BUILD)/test_anchor_unit.log
	@rm -rf $(BUILD)/anchor-verifier-tmp; $(BUILD)/test_anchor_verifier $(BUILD)/anchor-verifier-tmp tests/golden/anchor_policy $(BUILD)/pchie_anchor$(EXE) > $(BUILD)/test_anchor_verifier.log 2>&1 || { cat $(BUILD)/test_anchor_verifier.log; echo "test_anchor_verifier FAILED"; exit 1; }; tail -n 1 $(BUILD)/test_anchor_verifier.log
	@$(BUILD)/pchie_ternary_measure$(EXE) all 4 > $(BUILD)/ternary_measure_all.txt
	@awk -f tests/mask_ternary_measure.awk $(BUILD)/ternary_measure_all.txt > $(BUILD)/ternary_measure_all_masked.txt
	@cmp -s $(BUILD)/ternary_measure_all_masked.txt tests/golden/ternary_measure_all_masked.txt && echo "ternary measure: tables identical to the C++ all 4 oracle (timings masked)" || { diff tests/golden/ternary_measure_all_masked.txt $(BUILD)/ternary_measure_all_masked.txt; exit 1; }
	@$(BUILD)/pchie_research_tool$(EXE) > $(BUILD)/research_tool_usage.txt 2>&1; test $$? = 2
	@cmp -s $(BUILD)/research_tool_usage.txt tests/golden/research_tool_usage.txt && echo "research tool: usage identical to the C++ tool" || { diff tests/golden/research_tool_usage.txt $(BUILD)/research_tool_usage.txt; exit 1; }
	@$(BUILD)/pchie_research_tool$(EXE) verify tests/fixtures/research_side.jsonl > $(BUILD)/research_tool_verify.txt
	@cmp -s $(BUILD)/research_tool_verify.txt tests/golden/research_tool_verify.txt && echo "research tool: verify identical to the C++ tool" || { diff tests/golden/research_tool_verify.txt $(BUILD)/research_tool_verify.txt; exit 1; }
	@$(BUILD)/pchie_research_tool$(EXE) freeze $(BUILD)/research_tool_dyn.txt tests/fixtures/research_side.jsonl > $(BUILD)/research_tool_freeze.txt
	@cmp -s $(BUILD)/research_tool_freeze.txt tests/golden/research_tool_freeze.txt && cmp -s $(BUILD)/research_tool_dyn.txt tests/golden/research_tool_dyn.txt && echo "research tool: freeze stdout and model identical to the C++ tool" || { diff tests/golden/research_tool_freeze.txt $(BUILD)/research_tool_freeze.txt; diff tests/golden/research_tool_dyn.txt $(BUILD)/research_tool_dyn.txt; exit 1; }
	@printf '%s\n' '{"cmd":"list"}' '{"cmd":"make","plug":"lithokraft.maze.b1"}' '{"cmd":"reset","seed":42}' '{"cmd":"grade"}' '{"cmd":"step","action":0}' '{"cmd":"step","action":1}' '{"cmd":"grade"}' '{"cmd":"reset","seed":7}' '{"cmd":"step","action":99}' '{"cmd":"close"}' | $(BUILD)/pchie_plug_server$(EXE) > $(BUILD)/plug_server_session.txt
	@cmp -s $(BUILD)/plug_server_session.txt tests/golden/plug_server_session.txt && echo "plug server: list/make/reset/step/grade session identical to the C++ tool" || { diff tests/golden/plug_server_session.txt $(BUILD)/plug_server_session.txt; exit 1; }
	@$(BUILD)/pchie_neml$(EXE) > $(BUILD)/neml_usage.txt 2> $(BUILD)/neml_usage.err.txt; test $$? = 2
	@cmp -s $(BUILD)/neml_usage.err.txt tests/golden/neml_usage.err.txt && echo "neml CLI: usage identical to the C++ tool" || { diff tests/golden/neml_usage.err.txt $(BUILD)/neml_usage.err.txt; exit 1; }
	@rm -rf $(BUILD)/neml-empty && mkdir -p $(BUILD)/neml-empty
	@$(BUILD)/pchie_neml$(EXE) --neml $(BUILD)/neml-empty --status > $(BUILD)/neml_empty_status.raw.txt
	@sed 's|$(abspath $(BUILD))/neml-empty|DIR|g; s|$(BUILD)/neml-empty|DIR|g' $(BUILD)/neml_empty_status.raw.txt > $(BUILD)/neml_empty_status.txt
	@cmp -s $(BUILD)/neml_empty_status.txt tests/golden/neml_empty_status.txt && echo "neml CLI: empty --status identical to the C++ tool (path masked)" || { diff tests/golden/neml_empty_status.txt $(BUILD)/neml_empty_status.txt; exit 1; }
	@$(BUILD)/pchie_neml$(EXE) --neml $(BUILD)/neml-empty --priors > $(BUILD)/neml_empty_priors.txt
	@cmp -s $(BUILD)/neml_empty_priors.txt tests/golden/neml_empty_priors.txt && echo "neml CLI: empty --priors identical to the C++ tool" || { diff tests/golden/neml_empty_priors.txt $(BUILD)/neml_empty_priors.txt; exit 1; }
	@$(BUILD)/pchie_neml$(EXE) --neml $(BUILD)/neml-empty --verify > $(BUILD)/neml_empty_verify.raw.txt
	@sed 's|$(abspath $(BUILD))/neml-empty|DIR|g; s|$(BUILD)/neml-empty|DIR|g' $(BUILD)/neml_empty_verify.raw.txt > $(BUILD)/neml_empty_verify.txt
	@cmp -s $(BUILD)/neml_empty_verify.txt tests/golden/neml_empty_verify.txt && echo "neml CLI: empty --verify identical to the C++ tool (path masked)" || { diff tests/golden/neml_empty_verify.txt $(BUILD)/neml_empty_verify.txt; exit 1; }
	@$(BUILD)/pchie_neml$(EXE) --neml $(BUILD)/neml-empty --repair-tail > $(BUILD)/neml_empty_repair.raw.txt
	@sed 's|$(abspath $(BUILD))/neml-empty|DIR|g; s|$(BUILD)/neml-empty|DIR|g' $(BUILD)/neml_empty_repair.raw.txt > $(BUILD)/neml_empty_repair.txt
	@cmp -s $(BUILD)/neml_empty_repair.txt tests/golden/neml_empty_repair.txt && echo "neml CLI: empty --repair-tail identical to the C++ tool (path masked)" || { diff tests/golden/neml_empty_repair.txt $(BUILD)/neml_empty_repair.txt; exit 1; }
	@$(BUILD)/test_visnav_pure > $(BUILD)/test_visnav_pure.log
	@cmp -s $(BUILD)/test_visnav_pure.log tests/golden/visnav_pure.txt && echo "visnav pure: stdout identical to the 7227c05 visnav_pure_test oracle (64/64)" || { diff tests/golden/visnav_pure.txt $(BUILD)/test_visnav_pure.log; exit 1; }
	@$(BUILD)/test_rl_l1l2 --root $${TMPDIR:-/tmp}/pchie-rl-l1l2 > $(BUILD)/test_rl_l1l2.log
	@sed -i "s|$${TMPDIR:-/tmp}/pchie-rl-l1l2|/tmp/pchie-rl-l1l2|g" $(BUILD)/test_rl_l1l2.log
	@cmp -s $(BUILD)/test_rl_l1l2.log tests/golden/rl_l1l2_unit.txt && echo "rl l1l2: --unit stdout identical to build-orig/pchie_rl_l1l2_test --unit" || { diff tests/golden/rl_l1l2_unit.txt $(BUILD)/test_rl_l1l2.log; exit 1; }
	@awk '!/\[NEML\] (lock:|threads:|processes:)/' $(BUILD)/test_neml.log > $(BUILD)/neml_nolock.txt
	@awk '!/\[NEML\] (lock:|threads:|processes:)/' tests/golden/neml_nomodel_cpp.txt > $(BUILD)/neml_cpp_nolock.txt
	@cmp -s $(BUILD)/neml_nolock.txt $(BUILD)/neml_cpp_nolock.txt && echo "neml: non-lock lines identical to the C++ no-model oracle (lock section: refuse-instead-of-wait, documented deviation)" || { diff $(BUILD)/neml_cpp_nolock.txt $(BUILD)/neml_nolock.txt; exit 1; }
	@cmp -s $(BUILD)/test_neml.log tests/golden/neml_nomodel.txt && echo "neml: full stdout matches the C golden (adapted lock lines)" || { diff tests/golden/neml_nomodel.txt $(BUILD)/test_neml.log; exit 1; }
# WF-06: the visnav extract check compares the C extractor's output on the
# 7227c05 C++ source ($(ORIG_SRC)/vision/pchie_lk_visnav.cpp) against the
# golden pure.inc. That source is an external oracle: it is not in this
# repository. Per Gizmo's decision (2026-12-30) the check is its own target
# that reports itself, instead of a step that halts core-test. With the
# source present it runs the full comparison and fails on any mismatch;
# without it, it prints the BLOCKED line and succeeds, so the gap is
# reported on every battery run, never hidden and never a hard stop.
visnav-oracle-test: $(BUILD)/pchie_visnav_extract$(EXE)
	@if [ -f $(ORIG_SRC)/vision/pchie_lk_visnav.cpp ]; then \
	  $(BUILD)/pchie_visnav_extract$(EXE) $(ORIG_SRC)/vision/pchie_lk_visnav.cpp $(BUILD)/visnav_pure.inc | grep -x 'regions 4' && \
	  cmp -s $(BUILD)/visnav_pure.inc tests/golden/visnav_pure.inc && echo "visnav extract (external oracle): pure.inc identical to the Python extractor on 7227c05 pchie_lk_visnav.cpp" || { diff tests/golden/visnav_pure.inc $(BUILD)/visnav_pure.inc; exit 1; }; \
	else \
	  echo "visnav extract (external oracle): BLOCKED, $(ORIG_SRC)/vision/pchie_lk_visnav.cpp is not in this repository (WF-06); the extract comparison against tests/golden/visnav_pure.inc cannot run without the 7227c05 C++ source"; \
	fi
$(BUILD)/test_e2e: tests/test_e2e.c tests/test_util.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_e2e.c tests/test_util.c $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
clean:
	rm -rf $(BUILD)
MUX_PARTS = pchie_hemispheres_c:pchie_hemispheres_entry pchie_ternary_convert:pchie_ternary_convert_entry pchie_ternary_pack:pchie_ternary_pack_entry pchie_generate_c:pchie_generate_entry
MUX_OBJ = $(foreach p,$(MUX_PARTS),$(BUILD)/mux/$(word 1,$(subst :, ,$(p))).o)
# GZ-003: the mux objects compile outside $(OBJ); they carry the same stamp dependency.
$(MUX_OBJ): $(BUILD)/pchie_config.stamp
$(BUILD)/mux/%.o: tools/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -DPCHIE_TOOL_ENTRY=$(word 2,$(subst :, ,$(filter $*:%,$(MUX_PARTS)))) -c $< -o $@
$(BUILD)/pchie_c$(EXE): tools/pchie_c.c $(MUX_OBJ) $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) tools/pchie_c.c $(MUX_OBJ) $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
$(BUILD)/%_fuzz: fuzz/%_fuzz.c fuzz/mt64.h $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
# The C++ fuzz drivers' counts for the same arguments (CTest smoke runs: 200000 iterations, seed 1).
fuzz-smoke: $(BUILD)/hemi_set_fuzz $(BUILD)/ternary_manifest_fuzz
	$(BUILD)/hemi_set_fuzz 200000 1 | grep -x 'pchie_hemi_set_fuzz: 200000 inputs, 20356 parsed, no crash, no invariant broken'
	$(BUILD)/ternary_manifest_fuzz 200000 1 | grep -x 'pchie_ternary_manifest_fuzz: 200000 inputs, 25833 accepted, no crash, no invariant broken'
$(BUILD)/g4_dump: tests/g4_dump.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
$(BUILD)/g4_fidelity: tests/g4_fidelity.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@

# Gemma4 runtime parity: the tiny synthetic GGUF, dumps whose SHA256 came from the C++ oracle
# (parity/g4/ref/g4_ref_dump.cpp), and generate run hashes recorded from the original pchie_generate.
G4_MUTS = $(sort $(foreach n,1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22,$(BUILD)/g4/m$(n).gguf))
g4-test: $(BUILD)/g4_dump$(EXE) $(BUILD)/make_g4_fixture$(EXE) $(BUILD)/pchie_generate_c$(EXE)
	@mkdir -p $(BUILD)/g4
	$(BUILD)/make_g4_fixture $(BUILD)/g4/tiny.gguf > /dev/null
	$(BUILD)/make_g4_fixture $(BUILD)/g4/tiny-bos.gguf --add-bos > /dev/null
	@for n in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22; do $(BUILD)/make_g4_fixture $(BUILD)/g4/m$$n.gguf --mutate $$n > /dev/null || exit 1; done
	$(BUILD)/g4_dump $(BUILD)/g4/tiny.gguf 4 > $(BUILD)/g4_dump.txt
	$(BUILD)/g4_dump $(BUILD)/g4/tiny-bos.gguf 1 > $(BUILD)/g4_bos.txt
	$(BUILD)/g4_dump $(BUILD)/g4/tiny.gguf 2 $(G4_MUTS) > $(BUILD)/g4_load.txt
	cd $(BUILD) && sha256sum -c $(CURDIR)/tests/golden/g4_dump.sha256
	@fail=0; while IFS='|' read -r t n m p h; do \
	  got=$$($(BUILD)/pchie_generate_c $(BUILD)/g4/tiny.gguf $$t $$n $$m "$$p" 2>&1 | grep -o 'run hash=0x[0-9A-F]*'); \
	  if [ "$$got" != "$$h" ]; then echo "g4 generate MISMATCH t=$$t n=$$n $$m '$$p': $$got vs $$h"; fail=1; fi; \
	done < tests/golden/g4_generate.txt; [ $$fail = 0 ] && echo "g4 generate: 24/24 run hashes match the original"

# Fresh-prefix reconstruction (register claim T1-G4-FIDELITY, Gizmo's T1-G4 review Section 3): a branch
# forked back to position 12 after advancing to 40 with swa history retained must be bit-identical to a
# fresh branch replayed directly to 12, over the state at 12 and six subsequent forward passes, and the
# comparison output must itself be identical at 1, 4 and 8 threads. Standalone target: not wired into
# the test target, so the established battery is unchanged.
g4-fidelity-test: $(BUILD)/g4_fidelity$(EXE) $(BUILD)/make_g4_fixture$(EXE)
	@mkdir -p $(BUILD)/g4
	$(BUILD)/make_g4_fixture $(BUILD)/g4/tiny.gguf > /dev/null
	@for t in 1 4 8; do $(BUILD)/g4_fidelity $(BUILD)/g4/tiny.gguf $$t > $(BUILD)/g4_fidelity_$$t.txt || { cat $(BUILD)/g4_fidelity_$$t.txt; echo "g4 fidelity: DIVERGENT at $$t threads"; exit 1; }; done
	@cmp -s $(BUILD)/g4_fidelity_1.txt $(BUILD)/g4_fidelity_4.txt && cmp -s $(BUILD)/g4_fidelity_1.txt $(BUILD)/g4_fidelity_8.txt && echo "g4 fidelity: fresh-prefix reconstruction identical, and identical at 1 4 8 threads" || { echo "g4 fidelity: thread mismatch"; diff $(BUILD)/g4_fidelity_1.txt $(BUILD)/g4_fidelity_4.txt; diff $(BUILD)/g4_fidelity_1.txt $(BUILD)/g4_fidelity_8.txt; exit 1; }

$(BUILD)/cuda_lane_emu: tests/cuda_lane_emu.c include/pchie_c/g4_kernels.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(EXTRA_LDFLAGS) $(LDLIBS) -o $@

lane-test: $(BUILD)/cuda_lane_emu
	$(BUILD)/cuda_lane_emu
include peachy/peachy.mk

# The Gemma 4 hemispheres backend on the tiny model (d_ple 128 variant + a layer-3 ternary folder) against
# goldens from the UNMODIFIED tools/pchie_hemispheres.cpp built with a CPU CudaBackend shim
# (parity/hemi_g4/ref). Timing lines are dropped; hemispheres.mjl carries Mjolnir's wall-clock time.
hemi-g4-test: $(BUILD)/pchie_hemispheres_c$(EXE) $(BUILD)/make_g4_fixture$(EXE)
	@rm -rf $(BUILD)/hg4 && mkdir -p $(BUILD)/hg4/tern $(BUILD)/hg4/DATA
	$(BUILD)/make_g4_fixture $(BUILD)/hg4/hemi.gguf --hemi $(BUILD)/hg4/tern > /dev/null
	$(BUILD)/pchie_hemispheres_c --backend c probe --gguf $(BUILD)/hg4/hemi.gguf --ternary $(BUILD)/hg4/tern --tail-from 3 --threads 3 | grep -v 'tok/s' > $(BUILD)/hemi_g4_probe.txt
ifeq ($(MJ_HEMI),none)
	@echo "hemi-g4 run SKIPPED (MJ_HEMI=none: the run needs the mj_hemi gate)"
else
	cd $(BUILD)/hg4 && $(abspath $(BUILD))/pchie_hemispheres_c --backend c run --gguf hemi.gguf --ternary tern --mjolnir $(MJ_HEMI) --tail-from 3 --train-mazes 3 --holdout-mazes 4 --threads 4 --save-model --data DATA | grep -v -e 'tok/s' -e '^model work: ' > ../hemi_g4_run.txt
	cd $(BUILD)/hg4/DATA && find . -type f ! -name hemispheres.mjl | LC_ALL=C sort | xargs sha256sum > ../../hemi_g4_files.txt
	cd $(BUILD) && sha256sum -c $(CURDIR)/tests/golden/hemi_g4.sha256
endif

# Thread-count hash gate: the same outputs must hash identically at 1, 4 and 8 threads.
# GZ-004 (Gizmo's Christmas audit, Medium, test infrastructure): the gate used to hash
# program output through shell pipelines, so a failed producer's empty output hashed
# cleanly and the pipeline exited 0; identical failures could theoretically produce
# identical hashes. Gizmo verified this with an isolated negative control (failed
# producer, SHA-256 of empty output, pipeline exit 0). This identifies a weakness in
# the acceptance instrument and does NOT by itself invalidate prior results. The gate
# is now hardened: every gated program's output is captured to a file first, and the
# gate requires (a) the producer process itself exits 0, (b) the output is nonempty,
# (c) each per-thread record file holds exactly the expected 14 entries, and (d) the
# hash comparison across thread counts succeeds. A failure anywhere fails the gate.
GATE_THREADS ?= 1 4 8
thread-gate: $(BUILD)/test_harness_eval $(BUILD)/test_research $(BUILD)/test_mcts_search $(BUILD)/test_rollouts_at $(BUILD)/test_maze $(BUILD)/test_gauntlet $(BUILD)/test_injection $(BUILD)/test_budget $(BUILD)/test_retry $(BUILD)/test_maze_rl $(BUILD)/test_trace_curriculum $(BUILD)/g4_dump$(EXE) $(BUILD)/make_g4_fixture$(EXE) $(BUILD)/pchie_generate_c$(EXE) $(BUILD)/pchie_hemispheres_c$(EXE)
	@mkdir -p $(BUILD)/tgate/tern && $(BUILD)/make_g4_fixture $(BUILD)/tgate/tiny.gguf > /dev/null && $(BUILD)/make_g4_fixture $(BUILD)/tgate/hemi.gguf --hemi $(BUILD)/tgate/tern > /dev/null
	@rm -f $(BUILD)/tgate/*.h $(BUILD)/tgate/*.out; fail=0; \
	run_gate() { name=$$1; shift; out=$(BUILD)/tgate/$$name.$${t}.out; \
	  if "$$@" > $$out 2>&1; then :; else echo "thread-gate: $$name FAILED to run at $$t threads (producer exit nonzero)"; fail=1; return; fi; \
	  if [ ! -s $$out ]; then echo "thread-gate: $$name produced EMPTY output at $$t threads"; fail=1; return; fi; \
	  printf '%s %s\n' "$$(sha256sum < $$out | cut -c1-64)" "$$name" >> $(BUILD)/tgate/$$t.h; }; \
	for t in $(GATE_THREADS); do \
	  run_gate g4_dump $(BUILD)/g4_dump $(BUILD)/tgate/tiny.gguf $$t; \
	  if $(BUILD)/pchie_generate_c $(BUILD)/tgate/tiny.gguf $$t 40 chat 'hello <mask> world' > $(BUILD)/tgate/generate.$${t}.out 2>&1; then \
	    gen_hash=$$(grep -o 'run hash=0x[0-9A-F]*' $(BUILD)/tgate/generate.$${t}.out | head -n 1); \
	    if [ -n "$$gen_hash" ]; then printf '%s generate\n' "$$gen_hash" >> $(BUILD)/tgate/$$t.h; else echo "thread-gate: generate produced no run hash at $$t threads"; fail=1; fi; \
	  else echo "thread-gate: generate FAILED to run at $$t threads (producer exit nonzero)"; fail=1; fi; \
	  run_gate mcts_search env PCHIE_MODEL=$(BUILD)/tgate/tiny.gguf PCHIE_NEML=0 PCHIE_THREADS=$$t $(BUILD)/test_mcts_search; \
	  run_gate rollouts $(BUILD)/test_rollouts_at $$t; \
	  run_gate harness_eval $(BUILD)/test_harness_eval --workers $$t; \
	  run_gate research $(BUILD)/test_research --workers $$t; \
	  run_gate maze env PCHIE_MODEL=$(BUILD)/tgate/tiny.gguf PCHIE_NEML=0 PCHIE_THREADS=$$t $(BUILD)/test_maze; \
	  run_gate gauntlet env PCHIE_MODEL=$(BUILD)/tgate/tiny.gguf PCHIE_NEML=0 PCHIE_THREADS=$$t $(BUILD)/test_gauntlet; \
	  run_gate injection env PCHIE_MODEL=$(BUILD)/tgate/tiny.gguf PCHIE_NEML=0 PCHIE_THREADS=$$t $(BUILD)/test_injection; \
	  run_gate budget env PCHIE_MODEL=$(BUILD)/tgate/tiny.gguf PCHIE_NEML=0 PCHIE_THREADS=$$t $(BUILD)/test_budget; \
	  run_gate trace_l1 env PCHIE_MODEL=$(BUILD)/tgate/tiny.gguf PCHIE_NEML=0 PCHIE_THREADS=$$t $(BUILD)/test_trace_curriculum; \
	  run_gate retry env PCHIE_MODEL=$(BUILD)/tgate/tiny.gguf PCHIE_NEML=0 PCHIE_THREADS=$$t $(BUILD)/test_retry --dump; \
	  run_gate maze_rl env PCHIE_MODEL=$(BUILD)/tgate/tiny.gguf PCHIE_NEML=0 PCHIE_THREADS=$$t $(BUILD)/test_maze_rl --dump-fast; \
	  if $(BUILD)/pchie_hemispheres_c --backend c probe --gguf $(BUILD)/tgate/hemi.gguf --ternary $(BUILD)/tgate/tern --tail-from 3 --threads $$t > $(BUILD)/tgate/hemi_probe.$${t}.raw 2>&1; then \
	    grep -v 'tok/s' $(BUILD)/tgate/hemi_probe.$${t}.raw > $(BUILD)/tgate/hemi_probe.$${t}.out; \
	    if [ -s $(BUILD)/tgate/hemi_probe.$${t}.out ]; then printf '%s hemi_probe\n' "$$(sha256sum < $(BUILD)/tgate/hemi_probe.$${t}.out | cut -c1-64)" >> $(BUILD)/tgate/$$t.h; else echo "thread-gate: hemi_probe produced EMPTY output at $$t threads"; fail=1; fi; \
	  else echo "thread-gate: hemi_probe FAILED to run at $$t threads (producer exit nonzero)"; fail=1; fi; \
	done; set -- $(GATE_THREADS); first=$$1; ok=1; [ $$fail = 1 ] && ok=0; \
	for t in $(GATE_THREADS); do n=$$(wc -l < $(BUILD)/tgate/$$t.h); [ "$$n" = 14 ] || { echo "thread-gate: $$t.h has $$n entries, expected 14"; ok=0; }; cmp -s $(BUILD)/tgate/$$first.h $(BUILD)/tgate/$$t.h || { echo "thread-gate MISMATCH at $$t threads"; diff $(BUILD)/tgate/$$first.h $(BUILD)/tgate/$$t.h; ok=0; }; done; \
	cat $(BUILD)/tgate/$$first.h; [ $$ok = 1 ] && echo "thread-gate: identical at $(GATE_THREADS) threads" || { echo "thread-gate: FAILED"; exit 1; }

# Model-backed tests against the C++ output on the tiny fixture (golden = the 7227c05 test binary's stdout+stderr).
# TMPDIR: test_trace_curriculum prints its scratch answer-key path, which embeds the
# resolved temp root; the loop below normalizes that root back to the golden's /tmp
# spelling before comparing, so the battery passes under any TMPDIR without pinning
# the golden to one machine's temp location. The same treatment covers the
# test_rl_l1l2 --root in core-test.
model-test: $(addprefix $(BUILD)/,$(MODEL_TESTS)) $(BUILD)/test_trace_grader $(BUILD)/test_stageb_door $(BUILD)/test_rl_contract $(BUILD)/test_rl_run_compare $(BUILD)/test_harness_eval $(BUILD)/test_research $(BUILD)/make_g4_fixture$(EXE)
	@mkdir -p $(BUILD)/tg && $(BUILD)/make_g4_fixture $(BUILD)/tg/tiny.gguf > /dev/null
	@PCHIE_MODEL=$(BUILD)/tg/tiny.gguf PCHIE_NEML=0 $(BUILD)/test_mcts_search > $(BUILD)/mcts_search_tiny.txt 2>&1; \
	  cmp -s $(BUILD)/mcts_search_tiny.txt tests/golden/mcts_search_tiny.txt && echo "mcts search: identical to the C++ test on the tiny fixture" || { diff $(BUILD)/mcts_search_tiny.txt tests/golden/mcts_search_tiny.txt; exit 1; }
	@$(BUILD)/test_harness_eval --dir $(BUILD) | grep 'harness eval compass' > $(BUILD)/harness_eval_compass.txt; cmp -s $(BUILD)/harness_eval_compass.txt tests/golden/harness_eval_compass.txt && echo "harness eval: compass digest and side-chain head identical to the C++ test" || { diff $(BUILD)/harness_eval_compass.txt tests/golden/harness_eval_compass.txt; exit 1; }
	@$(BUILD)/test_rl_contract > $(BUILD)/rl_contract.txt; cmp -s $(BUILD)/rl_contract.txt tests/golden/rl_contract.txt && echo "rl contract: identical to the C++ pchie_rl_contract_test (L1-L6 contracts, label stubs)" || { diff $(BUILD)/rl_contract.txt tests/golden/rl_contract.txt; exit 1; }
	@$(BUILD)/test_rl_run_compare > $(BUILD)/rl_run_compare.txt; cmp -s $(BUILD)/rl_run_compare.txt tests/golden/rl_run_compare.txt && echo "rl run-compare: identical to the C++ pchie_rl_run_compare_test" || { diff $(BUILD)/rl_run_compare.txt tests/golden/rl_run_compare.txt; exit 1; }
	@$(BUILD)/test_spine > $(BUILD)/spine.txt; cmp -s $(BUILD)/spine.txt tests/golden/spine.txt && echo "spine: identical to the C++ test" || { diff $(BUILD)/spine.txt tests/golden/spine.txt; exit 1; }
	@mkdir -p $(BUILD)/model-research && $(BUILD)/test_research --dir $(BUILD)/model-research | grep '^  ' > $(BUILD)/research_lines.txt; cmp -s $(BUILD)/research_lines.txt tests/golden/research_lines.txt && echo "research: every printed line identical to the C++ test" || { diff $(BUILD)/research_lines.txt tests/golden/research_lines.txt; exit 1; }
	@$(BUILD)/test_scaled_pit_maze --unit > $(BUILD)/scaled_pit_maze_unit.txt; head -n 14 $(BUILD)/scaled_pit_maze_unit.txt | cmp -s - tests/golden/scaled_pit_maze_unit.txt && echo "scaled pit maze: geometry lines identical to the C++ --unit run" || { head -n 14 $(BUILD)/scaled_pit_maze_unit.txt | diff - tests/golden/scaled_pit_maze_unit.txt; exit 1; }
	@PCHIE_MODEL=$(BUILD)/tg/tiny.gguf PCHIE_NEML=0 $(BUILD)/test_scaled_pit_maze 2>&1 | sed -E 's/wall_clock_s=[0-9.]+/wall_clock_s=X/; s/run2=[0-9.]+/run2=X/' > $(BUILD)/scaled_pit_maze_tiny.txt; \
	  cmp -s $(BUILD)/scaled_pit_maze_tiny.txt tests/golden/scaled_pit_maze_tiny_masked.txt && echo "scaled pit maze: unit driver and real section identical to the C++ test on the tiny fixture (timings masked; Little Nemo weights are workstation-only)" || { diff $(BUILD)/scaled_pit_maze_tiny.txt tests/golden/scaled_pit_maze_tiny_masked.txt; exit 1; }
	@for g in maze mirror_sim gauntlet injection budget trace_curriculum; do PCHIE_MODEL=$(BUILD)/tg/tiny.gguf PCHIE_NEML=0 $(BUILD)/test_$$g > $(BUILD)/$${g}_tiny.txt 2>&1; \
	  if [ "$$g" = trace_curriculum ]; then sed -i "s|$${TMPDIR:-/tmp}|/tmp|g" $(BUILD)/$${g}_tiny.txt; if command -v cygpath >/dev/null 2>&1; then sed -i 's|\\\\|/|g' $(BUILD)/$${g}_tiny.txt; wt=$$(cygpath -w /tmp | sed 's|\\\\|/|g'); sed -i "s|$$wt|/tmp|g" $(BUILD)/$${g}_tiny.txt; fi; fi; \
	  cmp -s $(BUILD)/$${g}_tiny.txt tests/golden/$${g}_tiny.txt || { diff $(BUILD)/$${g}_tiny.txt tests/golden/$${g}_tiny.txt; echo "$$g differs from the C++ test"; exit 1; }; done; \
	  $(BUILD)/test_maze --dump > $(BUILD)/maze_dump.txt; cmp -s $(BUILD)/maze_dump.txt tests/golden/maze_dump.txt || { diff $(BUILD)/maze_dump.txt tests/golden/maze_dump.txt; echo "maze dump differs from parity/maze_driver_dump.cpp"; exit 1; }; \
	  $(BUILD)/test_trace_grader | cmp -s - tests/golden/trace_grader.txt || { echo "trace grader differs from the C++ test"; exit 1; }; \
	  $(BUILD)/test_stageb_door --unit | sed -E 's/wall_clock_s=[0-9.]+/wall_clock_s=X/' > $(BUILD)/stageb_door_unit.txt; \
	  cmp -s $(BUILD)/stageb_door_unit.txt tests/golden/stageb_door_unit.txt || { echo "stage b (--unit, timings masked) differs from the C++ test"; diff $(BUILD)/stageb_door_unit.txt tests/golden/stageb_door_unit.txt; exit 1; }; \
	  PCHIE_MODEL=$(BUILD)/tg/tiny.gguf PCHIE_NEML=0 $(BUILD)/test_stageb_door --workers 8 | sed -E 's/wall_clock_s=[0-9.]+/wall_clock_s=X/' > $(BUILD)/stageb_door_tiny.txt; \
	  cmp -s $(BUILD)/stageb_door_tiny.txt tests/golden/stageb_door_tiny.txt || { echo "stage b (tiny.gguf, --workers 8, timings masked) differs from the C++ test"; diff $(BUILD)/stageb_door_tiny.txt tests/golden/stageb_door_tiny.txt; exit 1; }; \
	  PCHIE_MODEL=$(BUILD)/tg/tiny.gguf PCHIE_NEML=0 $(BUILD)/test_retry > /dev/null || { echo "retry pieces FAILED"; exit 1; }; \
	  PCHIE_MODEL=$(BUILD)/tg/tiny.gguf PCHIE_NEML=0 $(BUILD)/test_retry --dump | cmp -s - tests/golden/retry_dump_tiny.txt || { echo "retry dump differs from parity/retry_dump.cpp"; exit 1; }; \
	  PCHIE_MODEL=$(BUILD)/tg/tiny.gguf PCHIE_NEML=0 $(BUILD)/test_maze_rl > /dev/null || { echo "maze rl self-checks FAILED"; exit 1; }; \
	  PCHIE_MODEL=$(BUILD)/tg/tiny.gguf PCHIE_NEML=0 $(BUILD)/test_maze_rl --dump-fast | cmp -s - tests/golden/maze_rl_dump_fast.txt || { echo "maze rl dump differs from parity/maze_rl_dump.cpp"; exit 1; }; \
	  echo "headless maze, mirror sim, determinism gauntlet, prompt injection, budget harness, trace grader, trace L1 curriculum, stage B --unit and the real section on tiny.gguf (--workers 8, timings masked), retry dump (FailureTrace + TraceL1RetryHarness), maze rl dump (MazeRl in HeadlessMaze): identical to the C++ tests on the tiny fixture; maze dump (134 configs) identical"
	@for g in pch_stack ncm_candidate ncm_join; do PCHIE_MODEL=$(BUILD)/tg/tiny.gguf PCHIE_NEML=0 $(BUILD)/test_$$g > $(BUILD)/$${g}_tiny.txt 2>&1; \
	  cmp -s $(BUILD)/$${g}_tiny.txt tests/golden/$${g}_tiny.txt || { diff $(BUILD)/$${g}_tiny.txt tests/golden/$${g}_tiny.txt; echo "$$g differs from the C++ test"; exit 1; }; done; \
	  $(BUILD)/test_ncm_join --unit > /dev/null || { echo "ncm join --unit FAILED"; exit 1; }; \
	  echo "pch stack, ncm candidate, ncm join: identical to the C++ tests on the tiny fixture (ncm join keeps the C++'s two Little-Nemo-only FAIL lines; --unit is green)"
	@$(BUILD)/test_harness_eval --dir $(BUILD) | grep '^  ' > $(BUILD)/harness_lines.txt; cmp -s $(BUILD)/harness_lines.txt tests/golden/harness_lines.txt && echo "harness: eval, plug and skill lines identical to the C++ test (plug task dbf917742fca55d4, skills 9e1c0a4689e35445)" || { diff $(BUILD)/harness_lines.txt tests/golden/harness_lines.txt; exit 1; }

# MCP stdio client (not in libpchie_c.a: the core never links it) against a fake game child.
$(BUILD)/test_mcp_stdio: tests/test_mcp_stdio.c src/mcp/mcp_stdio.c include/pchie_c/mcp_stdio.h $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_mcp_stdio.c src/mcp/mcp_stdio.c $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
mcp-test: $(BUILD)/test_mcp_stdio
	@$(BUILD)/test_mcp_stdio
