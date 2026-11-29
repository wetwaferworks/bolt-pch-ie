CC = gcc
AR = ar
BUILD ?= build
MJ_HEMI ?= $(abspath ../build-mjolnir/mj_hemi)
CPPFLAGS = -Iinclude -Isrc/ternary $(EXTRA_CPPFLAGS)
OPENMP ?= 1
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
SRC = $(wildcard src/*.c src/ternary/*.c src/nanoquant/*.c src/runtime/*.c src/ternary_core/*.c src/core/*.c)
ifeq ($(CUDA),1)
CUDA_OBJ = $(BUILD)/src/cuda/pchie_g4_cuda.o $(BUILD)/src/cuda/pchie_ternary_convert_cuda.o
SRC := $(filter-out src/ternary/pchie_ternary_convert_nocuda.c,$(SRC)) src/cuda/pchie_ternary_cuda_busy.c
CUDA_HOME ?= $(abspath $(dir $(NVCC))..)
# CUDA_NQ=1 (default with CUDA=1) adds the NanoQuant CUDA factorizer, which needs cuBLAS and cuSOLVER (headers and
# libraries under CUDA_BLAS_HOME; on the box only the two shared libraries, for a link check).
CUDA_NQ ?= 1
CUDA_BLAS_HOME ?= $(abspath $(CUDA_HOME)/../blas)
ifeq ($(CUDA_NQ),1)
CUDA_OBJ += $(BUILD)/src/cuda/pchie_nanoquant_cuda.o
NQ_CUDA_DEF = -DPCHIE_NANOQUANT_CUDA
LDLIBS += -L$(CUDA_BLAS_HOME)/lib -lcusolver -lcublas -Wl,--allow-shlib-undefined
endif
LDLIBS += -L$(CUDA_HOME)/lib64 -L$(CUDA_HOME)/lib -lcudart_static -lstdc++ -ldl -lrt  # nvcc host stubs need the C++ runtime (guards, personality)
else
SRC += src/cuda/g4_cuda_stub.c
endif
OBJ = $(patsubst %.c,$(BUILD)/%.o,$(SRC)) $(CUDA_OBJ)
TOOLS = pchie_generate_c pchie_cuda_gate_c pchie_hemispheres_synthetic make_g4_fixture pchie_hemispheres_c pchie_nanoquant_c pchie_nq_idle_c make_synthetic make_nq_fixture pchie_ternary_convert pchie_ternary_pack pchie_write_l6_stubs pchie_visnav_extract pc_math_proof
.PHONY: all test clean windows scan fuzz-smoke
TESTS = cuda_lane_emu g4_dump hemi_set_fuzz ternary_manifest_fuzz test_hemispheres parity_hemi_dump parity_nq_dump test_nanoquant test_nanoquant_recon test_nq_tools test_e2e
CORE_TESTS = test_ternary test_ternary_research test_det_math test_kernels test_crypto_util test_ratchet_chain test_hash_chain test_threadpool test_cuda_limits test_search_rules test_strict_standin_gate test_pch_gate test_join_order test_htn_domain test_htn_planner test_rl_flags test_minijson_limits
TESTS += $(CORE_TESTS)
all: $(addprefix $(BUILD)/,$(TOOLS)) $(addprefix $(BUILD)/,$(TESTS)) $(BUILD)/pchie_c$(EXE) peachy
$(BUILD)/libpchie_c.a: $(OBJ)
	$(AR) rcs $@ $^
$(BUILD)/src/cuda/pchie_g4_cuda.o: src/cuda/pchie_g4_cuda.cu include/pchie_c/g4_kernels.h include/pchie_c/g4_cuda_ops.h
	@mkdir -p $(dir $@)
	$(NVCC) $(NVCCFLAGS) -c $< -o $@
$(BUILD)/src/cuda/pchie_ternary_convert_cuda.o: src/cuda/pchie_ternary_convert_cuda.cu include/pchie/pchie_ternary_convert.h
	@mkdir -p $(dir $@)
	$(NVCC) $(NVCCFLAGS) -Isrc/ternary -c $< -o $@
$(BUILD)/src/cuda/pchie_nanoquant_cuda.o: src/cuda/pchie_nanoquant_cuda.cu include/pchie/pchie_nanoquant.h
	@mkdir -p $(dir $@)
	$(NVCC) $(NVCCFLAGS) -I$(CUDA_BLAS_HOME)/include -c $< -o $@
$(BUILD)/src/nanoquant/pchie_nanoquant.o: src/nanoquant/pchie_nanoquant.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(NQ_CUDA_DEF) $(CFLAGS) -c $< -o $@
$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
$(BUILD)/%: tools/%.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
$(BUILD)/test_hemispheres: tests/test_hemispheres.c tests/test_util.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_hemispheres.c tests/test_util.c $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
$(BUILD)/parity_hemi_dump: tests/parity_hemi_dump.c tests/test_util.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/parity_hemi_dump.c tests/test_util.c $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
test: all fuzz-smoke g4-test lane-test hemi-g4-test peachy-test core-test thread-gate
	$(BUILD)/test_hemispheres $(abspath $(BUILD)/test_hemispheres)
	$(BUILD)/parity_hemi_dump > $(BUILD)/hemi_dump.txt
	cd $(BUILD) && sha256sum -c ../tests/golden/hemi_dump.sha256
	if [ "$(MJ_HEMI)" = none ]; then echo "test_e2e SKIPPED (MJ_HEMI=none: no mj_hemi gate available)"; else $(BUILD)/test_e2e $(abspath $(BUILD)/pchie_hemispheres_synthetic) $(abspath $(BUILD)/make_synthetic) $(MJ_HEMI); fi
	$(BUILD)/parity_nq_dump > $(BUILD)/nq_dump.txt
	cd $(BUILD) && sha256sum -c ../tests/golden/nq_dump.sha256
	$(BUILD)/test_nanoquant
	$(BUILD)/test_nanoquant_recon
	$(BUILD)/test_nq_tools $(abspath $(BUILD)/pchie_nanoquant_c$(EXE)) $(abspath $(BUILD)/make_nq_fixture$(EXE))
windows:
	@mkdir -p build-win
	cd win && x86_64-w64-mingw32-windres utf8.rc -O coff -o ../build-win/utf8_res.o
	$(MAKE) CC=x86_64-w64-mingw32-gcc AR=x86_64-w64-mingw32-ar BUILD=build-win EXTRA_CPPFLAGS=-D__USE_MINGW_ANSI_STDIO=1 EXTRA_LDFLAGS="-static $(abspath build-win/utf8_res.o)" EXE=.exe LDLIBS_EXTRA=-lshell32 all
scan:
	@! nm -u $(OBJ) | grep -E 'pthread_mutex|pthread_cond|sem_(init|wait|post|timedwait|trywait|destroy)'
	@! find include src tests tools fuzz -type f | grep -Ei '\.(py|cpp|cc|cxx|hpp|cu|cuh)$$' | grep -vxE 'src/cuda/pchie_(g4|nanoquant|ternary_convert)_cuda.cu'
$(addprefix $(BUILD)/,$(CORE_TESTS)): $(BUILD)/%: tests/%.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
core-test: $(addprefix $(BUILD)/,$(CORE_TESTS))
	@for t in $(CORE_TESTS); do $(BUILD)/$$t > $(BUILD)/$$t.log 2>&1 || { cat $(BUILD)/$$t.log; echo "$$t FAILED"; exit 1; }; tail -n 1 $(BUILD)/$$t.log; done
$(BUILD)/test_e2e: tests/test_e2e.c tests/test_util.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_e2e.c tests/test_util.c $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
clean:
	rm -rf $(BUILD)
$(BUILD)/parity_nq_dump: tests/parity_nq_dump.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
$(BUILD)/test_nanoquant: tests/test_nanoquant.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
$(BUILD)/test_nanoquant_recon: tests/test_nanoquant_recon.c tests/test_fs.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_nanoquant_recon.c tests/test_fs.c $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
$(BUILD)/test_nq_tools: tests/test_nq_tools.c tests/test_fs.c $(BUILD)/libpchie_c.a
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_nq_tools.c tests/test_fs.c $(BUILD)/libpchie_c.a $(EXTRA_LDFLAGS) $(LDLIBS) -o $@
MUX_PARTS = pchie_hemispheres_c:pchie_hemispheres_entry pchie_nanoquant_c:pchie_nanoquant_entry pchie_ternary_convert:pchie_ternary_convert_entry pchie_ternary_pack:pchie_ternary_pack_entry pchie_generate_c:pchie_generate_entry
MUX_OBJ = $(foreach p,$(MUX_PARTS),$(BUILD)/mux/$(word 1,$(subst :, ,$(p))).o)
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
	cd $(BUILD) && sha256sum -c ../tests/golden/g4_dump.sha256
	@fail=0; while IFS='|' read -r t n m p h; do \
	  got=$$($(BUILD)/pchie_generate_c $(BUILD)/g4/tiny.gguf $$t $$n $$m "$$p" 2>&1 | grep -o 'run hash=0x[0-9A-F]*'); \
	  if [ "$$got" != "$$h" ]; then echo "g4 generate MISMATCH t=$$t n=$$n $$m '$$p': $$got vs $$h"; fail=1; fi; \
	done < tests/golden/g4_generate.txt; [ $$fail = 0 ] && echo "g4 generate: 24/24 run hashes match the original"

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
	cd $(BUILD) && sha256sum -c ../tests/golden/hemi_g4.sha256
endif

# Thread-count hash gate: the same outputs must hash identically at 1, 4 and 8 threads.
GATE_THREADS ?= 1 4 8
thread-gate: $(BUILD)/g4_dump$(EXE) $(BUILD)/make_g4_fixture$(EXE) $(BUILD)/pchie_generate_c$(EXE) $(BUILD)/parity_nq_dump$(EXE) $(BUILD)/pchie_hemispheres_c$(EXE)
	@mkdir -p $(BUILD)/tg/tern && $(BUILD)/make_g4_fixture $(BUILD)/tg/tiny.gguf > /dev/null && $(BUILD)/make_g4_fixture $(BUILD)/tg/hemi.gguf --hemi $(BUILD)/tg/tern > /dev/null
	@rm -f $(BUILD)/tg/*.h; for t in $(GATE_THREADS); do \
	  echo "$$($(BUILD)/g4_dump $(BUILD)/tg/tiny.gguf $$t | sha256sum | cut -c1-64) g4_dump" >> $(BUILD)/tg/$$t.h; \
	  echo "$$($(BUILD)/pchie_generate_c $(BUILD)/tg/tiny.gguf $$t 40 chat 'hello <mask> world' 2>&1 | grep -o 'run hash=0x[0-9A-F]*') generate" >> $(BUILD)/tg/$$t.h; \
	  echo "$$(OMP_NUM_THREADS=$$t $(BUILD)/parity_nq_dump | sha256sum | cut -c1-64) nq_dump" >> $(BUILD)/tg/$$t.h; \
	  echo "$$($(BUILD)/pchie_hemispheres_c --backend c probe --gguf $(BUILD)/tg/hemi.gguf --ternary $(BUILD)/tg/tern --tail-from 3 --threads $$t | grep -v 'tok/s' | sha256sum | cut -c1-64) hemi_probe" >> $(BUILD)/tg/$$t.h; \
	done; set -- $(GATE_THREADS); first=$$1; ok=1; for t in $(GATE_THREADS); do cmp -s $(BUILD)/tg/$$first.h $(BUILD)/tg/$$t.h || { echo "thread-gate MISMATCH at $$t threads"; diff $(BUILD)/tg/$$first.h $(BUILD)/tg/$$t.h; ok=0; }; done; \
	cat $(BUILD)/tg/$$first.h; [ $$ok = 1 ] && echo "thread-gate: identical at $(GATE_THREADS) threads"
