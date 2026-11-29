# TheWorkstation runs — prepared, NOT executed (each needs JD's go)

Nothing here has been run, and nothing has been copied to TheWorkstation. Placement is still undecided.
Never rebuild, rename or delete `D:\scratch\pchie-2026-11-17\build-rf-cuda\Release\pchie_nanoquant.exe`
(SHA-256 9855DDF5A1A5836ECC39F5ABC29E1AA4FDA7D3145E124E61A2A191A176F8021F). The C binaries keep the `_c` names.
Placeholders: `<TARGET_DIR>` = the approved C build folder, `<ORIG_BUILD>` = the original C++ Release folder,
`<E4B_MODEL.gguf>` = `D:\models\Bolt-E4B-4GB\Nemotron-3.5-Bolt-E4B-Q4_K_M.gguf` (read-only; do not run without JD's go).

## 0. Build (Windows CUDA build is unverified; on the box only Linux nvcc 13.0.88 was tested)
    make windows                                   # CPU-only .exe, verified under wine
    make CUDA=1 CUDA_NQ=1 BUILD=build-cuda         # needs CUDA 13 + cuBLAS/cuSOLVER on the target

## 1. CPU E4B generation parity (original vs C)
    <ORIG_BUILD>\pchie_generate.exe <E4B_MODEL.gguf> 4 40 chat "In two sentences, explain why the sky is blue." > orig_gen.txt
    <TARGET_DIR>\pchie_generate_c.exe --backend c <E4B_MODEL.gguf> 4 40 chat "In two sentences, explain why the sky is blue." > c_gen.txt
    fc /b orig_gen.txt c_gen.txt                   # tokens and logit hash must match; mask only timing lines

## 2. CUDA gate matrix (C gate, then the original gate with the same arguments)
    <TARGET_DIR>\pchie_cuda_gate_c.exe <E4B_MODEL.gguf> 4 48 -1 0 512 "In two sentences, explain why the sky is blue."
    rerun with (gpu_layers, gpu_head) = (0,0) (1,0) (N,0) (-1,0) (0,1) (1,1) (N,1) (-1,1)
    <ORIG_BUILD>\pchie_cuda_gate.exe  <same arguments>
    Pass: repeat GPU hashes equal, greedy tokens equal, all top-8 ranks equal; every logit bit difference is listed.

## 3. NanoQuant CUDA parity (never touch the live exe or its files; use copies of inputs in a new folder)
    <TARGET_DIR>\pchie_nanoquant_c.exe factor <COPY_OF_INPUT.safetensors> --out <NEW_DIR>\c --bits 1.0 --bits 0.8 --iters 400 --seed 0 --cuda
    compare <NEW_DIR>\c\*.nq1 byte for byte with the live exe's existing outputs (read-only).

## 4. Hemispheres with the real backend
    <TARGET_DIR>\pchie_hemispheres_c.exe probe --backend c <E4B_MODEL.gguf>
    <TARGET_DIR>\pchie_hemispheres_c.exe run --backend c <E4B_MODEL.gguf> --out <NEW_DIR>\hemi
    compare journal/evidence files against the original pchie_hemispheres.exe run with the same arguments.
