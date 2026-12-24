# Monocypher (vendored)

- Version: 4.0.2 (release tarball https://monocypher.org/download/monocypher-4.0.2.tar.gz)
- Tarball SHA-512 (matches the published monocypher-4.0.2.tar.gz.sha512):
  bf275d4c53ff94af6cdc723a4e002e9f080f4d1436c86c76bb37870b34807f1d7b32331d8ff8a1aeb369e946f3769021e03e63efac25b82efc5abf54dc084714
- License: dual CC0-1.0 / BSD-2-Clause (LICENCE.md, unmodified). Used under BSD-2-Clause; CC0 also applies.
- Files: src/monocypher.{c,h} and src/optional/monocypher-ed25519.{c,h} copied byte-for-byte, flattened into this folder. No local changes.
- Used by: blackbox/ (Ed25519 signing of Black Box checkpoints and END records, RFC 8032 via crypto_ed25519_*).

## sha256 manifest

5f8360e4c06ddcc584bdb4b210c6af824c4bb301e6a9a521869b6d90795ca4b3  third_party/monocypher/LICENCE.md
afe2b098c8569577a84488e0b98d276d1fba6506adea68bb9241a52111734c59  third_party/monocypher/monocypher.c
f78bb31255cfb7beba66afd2137f5194c8a025cf40488b6cc1e295234d43f374  third_party/monocypher/monocypher.h
7c9b16056cbd27521919e8a6f56a228808b9e718afc42e3d33f28c08e5abdee2  third_party/monocypher/monocypher-ed25519.c
bd546edcd468d64e28caa3dbf4b1d6bfad7435c0ce994723fd81aae26405121b  third_party/monocypher/monocypher-ed25519.h
