# Offset packs

`offsets_26.60.json` is the CaramelClient pack produced by
[Bedrock-Offsets](https://github.com/Lynxifyy/Bedrock-Offsets) (`caramel/offsets_26.60.json` at
v1.3.1, Apache-2.0). It records what the extractor found in `libminecraftpe.so` for that build:

- 6 access-chain class vtables and 7 ECS class vtables found;
- 22 items missing, including every entity-list function and field.

The missing items are missing because the library is stripped, not because the pack is old. Do not
fill them by hand: `preloader-offsets entity-seam` exits non-zero until a pack carries explicit
`field_offset` items, which is the same fail-closed contract the loader enforces.
