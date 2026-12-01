# Methodology — how Resolume Arena was analysed

**Target:** Resolume Arena 7.29.0 (build 33052), `C:\Program Files\Resolume Arena`, Windows x64.
**Date:** 2026-11-30.

## Scope: what was done

Everything here is **static, read-only analysis of files that ship with the install**. Nothing was run, patched, or disassembled.

| Technique | What it shows | Evidence file |
|---|---|---|
| Directory and file inventory | Product layout, bundled content, third-party libraries | [install-inventory.md](evidence/install-inventory.md) |
| Windows version resource | Exact version and vendor | (in inventory) |
| PE **import table** parsing, with a custom Python header parser | Which OS and graphics APIs and which libraries each binary links against | [pe-imports.md](evidence/pe-imports.md) |
| MSVC **RTTI type-name** extraction (regex `.?AV<Class>@<ns>@@`) | Internal class and module names, i.e. the architecture vocabulary | [rtti-classes.md](evidence/rtti-classes.md) |
| Keyword-filtered **string** extraction (ASCII and UTF-16) | Feature names, protocol support, embedded GLSL versions | [strings-highlights.md](evidence/strings-highlights.md) |
| Parsing the shipped **contextual help** XML | An authoritative list of every UI feature and what it does (411 topics) | [help-topics.md](evidence/help-topics.md) |
| Parsing the shipped **OpenAPI** spec (`rest/docs/swagger.yaml`) | The public data model and control surface (258 endpoints) | [rest-api.md](evidence/rest-api.md) |
| Mining **preset and composition XML** (`default/**`) | Serialization format and the parameter and animation model | [preset-xml-vocabulary.md](evidence/preset-xml-vocabulary.md) |
| Parsing **Wire patch** JSON graphs (`plugins/wire/*.wired`) | The node-graph system: node set and typed ports | [wire-patches.md](evidence/wire-patches.md) |
| Reading the MCP bundle manifest | AI-control integration | (in this doc's findings) |

## Scope: what was deliberately NOT done

- No disassembly or decompilation of code, no debugger, no runtime hooking.
- No license or registration logic was examined or bypassed.
- No proprietary code, shaders, or media were copied into this project. Evidence files hold names, counts, schemas, and short identifiers only. **Exception:** the public REST API is documented by Resolume.

> ⚖️ **Legal note — read this.** The Resolume EULA (`licenses/Resolume-License.txt`, §B, line 39) says: *"You may not reverse engineer, de-compile, disassemble … create derivative works from …"* the Software. The techniques here fall in two groups:
> - **Reading shipped documentation and data** (help XML, OpenAPI spec, presets, licenses, MCP manifest, file layout) is low-risk. Most of the feature map rests on this.
> - **Extracting import tables, RTTI names, and strings from `Arena.exe`** is binary inspection. It is lighter than disassembly, but it could still be read as "reverse engineering" under that clause. These sources (`pe-imports.md`, `rtti-classes.md`, `strings-highlights.md`) are kept separate so you can delete them, or keep them out of any public repo, if you decide that is the safer course. Nothing in the architecture plan *depends* on them: every architectural decision in `docs/plan/` can be justified from public sources (Resolume's own manual, the REST API docs, and open standards).
>
> This is not legal advice. If Palantir will be commercial, have a lawyer review this before you publish.
>
> This research is meant to support a **clean-room** re-implementation. Learn *what* the product does and *which open standards* it uses, then design your own implementation. Do not copy Resolume's code, shaders, presets, media, icons, UI text, or proprietary formats (DXV, `.avc`, `.wired`). Interop with *open* standards (FFGL, ISF, Spout, Syphon, NDI, OSC, MIDI, Art-Net/sACN, Ableton Link, Hap) is fair game, subject to each standard's own license.

## Reproducing

The scripts were throwaway Python (stdlib only: `struct`, `re`, `json`, `xml.etree`). Each evidence file states how it was generated, so the results can be regenerated against a newer Arena build to diff features between versions.
