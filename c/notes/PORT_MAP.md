# C++ test and tool map (close-out, 2026-11-29 1:01 PM ET pickup, finished this close-out;
updated 3:00 PM ET: NanoQuant removed; Nano Tensor will deliver weights directly to PCHIE.
CUDA acceleration (G4, ternary) stays with C fallbacks.)

Every CMake `add_executable` test/tool in the 7227c05 tree, plus the Python gym adapter and the visnav extractor. Status is one of:

- **Ported** — there is a C counterpart; golden or stdout compared where the box can run it.
- **Not ported** — with a reason (WIN32/LithoKraft, Python gym pending JD, GPU-only, etc.).
- **Deferred** — still open; not claimed done.

The pure-C core is `c/include`, `c/src`, `c/tests`, `c/tools`, `c/fuzz`. CUDA lives in optional `c/accel/` and is not in the core.

## Tests

| C++ target (7227c05) | C counterpart | Status |
| --- | --- | --- |
| pchie_spine_test | test_spine | Ported |
| pchie_timing_handshake_test | — | Deferred (no dedicated C test) |
| pchie_search_rules_test | test_search_rules | Ported |
| pchie_strict_standin_gate_test | test_strict_standin_gate | Ported |
| pchie_hash_chain_test | test_hash_chain | Ported |
| pchie_nemotron_test | runtime/nemo_model.c; exercised by maze / generate / ncm tests on the tiny fixture | Ported (library; Little Nemo cases are workstation-only) |
| pchie_pch_gate_test | test_pch_gate | Ported |
| pchie_cpu_leaf_path_test | covered in test_pch_stack / search path | Deferred as a standalone test |
| pchie_htn_domain_test | test_htn_domain | Ported |
| pchie_htn_planner_test | test_htn_planner | Ported |
| pchie_mcts_search_test | test_mcts_search | Ported |
| pchie_dualpool_stepback_test | — | Deferred (no dedicated C test) |
| pchie_ncm_candidate_test | test_ncm_candidate | Ported |
| pchie_pch_stack_test | test_pch_stack | Ported |
| pchie_htn_precondition_test | — | Deferred (no dedicated C test) |
| pchie_ncm_join_test | test_ncm_join | Ported |
| pchie_joined_stepback_test | — | Deferred (no dedicated C test) |
| pchie_bos_policy_test | add_bos path in g4-test / g4_dump | Deferred as a standalone test |
| pchie_identical_retry_stop_test | test_retry (test_rule section) | Ported (inside test_retry) |
| pchie_obs_contract_test | — | Deferred (no dedicated C test) |
| pchie_far_retry_test | test_retry (types + harness) | Ported (inside test_retry) |
| pchie_maze_test | test_maze | Ported |
| pchie_determinism_gauntlet_test | test_gauntlet | Ported |
| pchie_freeze_recovery_test | maze freeze path (test_maze) | Deferred as a standalone test |
| pchie_prompt_injection_test | test_injection | Ported |
| pchie_budget_timeout_test | test_budget | Ported |
| pchie_wander_regression_test | — | Deferred (no dedicated C test) |
| pchie_pit_fixture_test | — | Deferred (no dedicated C test) |
| pchie_mirror_sim_gate_test | test_mirror_sim | Ported |
| pchie_scaled_pit_maze_test | test_scaled_pit_maze | Ported |
| pchie_trace_grader_test | test_trace_grader | Ported |
| pchie_trace_curriculum_test | test_trace_curriculum | Ported |
| pchie_stageb_door_test | test_stageb_door | Ported |
| pchie_lithokraft_pilot_test | — | Not ported: WIN32 / LithoKraft game |
| pchie_minijson_limits_test | test_minijson_limits | Ported |
| pchie_gguf_probe / pchie_gguf_dump / pchie_gguf_validate_test / pchie_gemma4_load_validate_test | g4_dump + g4-test loader variants | Ported (dump / loader goldens; no standalone probe CLI) |
| pchie_kernels_test | test_kernels | Ported |
| pchie_generate | pchie_generate_c | Ported |
| pchie_cuda_gate | pchie_cuda_gate_c | Ported (compile-only on this box; no GPU) |
| pchie_fork_batching / pchie_search_gate / pchie_cuda_backend_guard_test | — | Deferred (CUDA tools; no GPU on the box to run them) |
| pchie_cuda_limits_test | test_cuda_limits | Ported |
| pchie_det_math_test | test_det_math | Ported |
| pchie_crypto_util_test | test_crypto_util | Ported |
| pchie_bounds_test | — | Deferred (no dedicated C test) |
| pchie_join_order_test | test_join_order | Ported |
| pchie_gate_split_test | — | Deferred (no dedicated C test) |
| pchie_rl_contract_test | test_rl_contract | Ported |
| pchie_rl_flags_test | test_rl_flags | Ported |
| pchie_research_test | test_research | Ported (including MazeAdvisor / ResearchAdvisor) |
| pchie_harness_test (task_eval, plugs, skills) | test_harness_eval | Ported |
| pchie_rl_l1l2_test | test_rl_l1l2 | Ported (`--unit` byte-identical to build-orig; `--maze`/`--bench`/`--seed-mem` need Little Nemo, not run on the box) |
| pchie_rl_run_compare_test | test_rl_run_compare | Ported |
| pchie_loop_guard_test | library in src/rl/loop_guard.c; used by maze / Stage B | Deferred as a standalone test (library is in the core) |
| pchie_ratchet_chain_test | test_ratchet_chain | Ported |
| pchie_chain_epoch_test | chain library (test_hash_chain / ratchet) | Deferred as a standalone test |
| pchie_tesla_stream_test | test_tesla_stream | Ported |
| pchie_anchor_unit_test | test_anchor_unit | Ported |
| pchie_anchor_verifier_test | test_anchor_verifier | Ported |
| pchie_threadpool_test | test_threadpool | Ported |
| pchie_neml_test | test_neml | Ported (lock section: refuse-instead-of-wait, documented) |
| pchie_ternary_test | test_ternary | Ported |
| pchie_ternary_research_test | test_ternary_research | Ported |
| pchie_ternary_pack_test / pchie_ternary_pack_cli_test | pchie_ternary_pack + convert/pack cases in make test | Ported (tool + cases; no separate named C test) |
| pchie_ternary_convert_test / pchie_ternary_convert_cli_test | pchie_ternary_convert + cases in make test | Ported (tool + cases; no separate named C test) |
| pchie_ternary_convert_cuda_test | accel ternary convert (compile-only) | Deferred as a runtime test (no GPU on the box) |
| pchie_nanoquant_test | — | Removed (NanoQuant removed; Nano Tensor will deliver weights directly to PCHIE) |
| pchie_nanoquant_recon_test | — | Removed (NanoQuant removed; Nano Tensor will deliver weights directly to PCHIE) |
| pchie_hemispheres_test | test_hemispheres + parity_hemi_dump | Ported |
| visnav_pure_test (not a CMake target; built from 7227c05 on the box) | test_visnav_pure | Ported (64/64 identical; build-orig has no visnav binary) |

## Tools

| C++ / original tool | C counterpart | Status |
| --- | --- | --- |
| tools/pchie_hemispheres.cpp | pchie_hemispheres_c, pchie_hemispheres_synthetic | Ported |
| tools/pchie_nanoquant.cpp | — | Removed (NanoQuant removed; Nano Tensor will deliver weights directly to PCHIE) |
| tools/pchie_nq_idle.cpp | — | Removed (NanoQuant removed; Nano Tensor will deliver weights directly to PCHIE) |
| tools/pchie_neml.cpp | pchie_neml | Ported |
| tools/pchie_plug_server.cpp | pchie_plug_server | Ported |
| tools/pchie_research_tool.cpp | pchie_research_tool | Ported |
| tools/pchie_ternary_measure.cpp | pchie_ternary_measure | Ported |
| tools/pchie_ternary_convert.c (already C) | pchie_ternary_convert | Ported (POSIX prelude) |
| tools/pchie_ternary_pack.c (already C) | pchie_ternary_pack | Ported (POSIX prelude) |
| tools/pchie_tesla_watcher.cpp | pchie_tesla_watcher | Ported |
| anchoring pchie_anchor | pchie_anchor | Ported |
| tests/pchie_generate.cpp | pchie_generate_c | Ported |
| tests/pchie_cuda_gate.cpp | pchie_cuda_gate_c | Ported (compile-only GPU lane on this box) |
| vision/scripts/extract.py | pchie_visnav_extract | Ported |
| L6 stub writer (scripts) | pchie_write_l6_stubs | Ported |
| tools/pchie_lk_pilot.cpp | — | Not ported: WIN32 / LithoKraft game launcher |
| vision/pchie_lk_visnav.cpp | PURE path only (visnav.c); full driver not ported | Not ported: WIN32 / LithoKraft + Vulkan capture |
| tools/gym/pchie_gym.py, test_pchie_gym.py | — | Not ported: Python gym adapter, parked pending JD's go |
| tools/maze-preview/maze_preview.cpp | — | Not ported: GUI preview, not required for the core |
| tools/install-pchie-nq-idle.cmd | — | Removed with NanoQuant; not a port target |

## Fuzz

| C++ target | C counterpart | Status |
| --- | --- | --- |
| pchie_hemi_set_fuzz | fuzz/hemi_set_fuzz.c | Ported |
| pchie_ternary_manifest_fuzz | fuzz/ternary_manifest_fuzz.c | Ported |
| pchie_fuzz, pchie_ternary_fuzz, pchie_ternary_convert_fuzz, pchie_ternary_pack_fuzz | — | Deferred (not in the C fuzz-smoke set) |

## Official-token 98/98

Deferred (as throughout this port). Not a missing file; needs JD's go.
