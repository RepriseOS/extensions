# Working rules

- Never guess. Addresses, struct offsets, Apple behaviour and RAM figures come from the RVX SDK's `osos-2.0.5.h`, Ghidra, the emulator or hardware. If you cannot find it, say so.
- First-party extensions name every Apple function, data address, hook site, struct offset, vtable slot, resource id, register and constant through `osos-2.0.5.h`. Never write one as a number. A local struct that mirrors an Apple one asserts its fields against the header names.
- A missing name goes to [RepriseOS/reversing](https://github.com/RepriseOS/reversing) first, as its `docs/symbols.md` describes. It reaches this repository with the next SDK pin in `.github/actions/rvx-sdk`.
- Raw sites take a `SITE_` name for the address and an `ADDR_` name for a vtable's expected pointer. Expected instruction words stay numeric.
- `python3 "$SDK/names.py" --header "$SDK/osos-2.0.5.h" --allow names.allow extensions themes tools` lists values written as numbers. CI runs it. `names.allow` lists test records and a vendored codec.
- Third-party extensions in the catalog may use raw addresses and raw sites. The submission check lists their raw values as notices.
- A change to an extension raises the `version` in its `manifest.toml` in the same commit.
- Verify in the emulator before saying a change works. Use `ipodvm` from the emulator repository. The test disk holds the booted `reprise.bin`. Quit only VMs you launched.
- Report measurements, progress and open problems in the conversation. Never in committed files.
- Never commit Apple firmware bytes, decrypted images or disk images.
- Keep the change to what was asked. Put unrelated findings in the conversation.
- Commit and push only when asked. No generated-by trailers in commit messages.
