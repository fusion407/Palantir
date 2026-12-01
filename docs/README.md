# Palantir docs

Palantir is a planned live visual-jockey (VJ) engine. These docs hold (1) a static analysis of Resolume Arena 7.29, used as a reference for features, and (2) the clean-room plan for Palantir.

## Research — what a pro VJ tool does
- [00-methodology.md](research/00-methodology.md): how the analysis was done, its limits, and a **legal note (read first)**
- [01-resolume-arena-feature-map.md](research/01-resolume-arena-feature-map.md): 16 core feature areas, each with evidence
- `research/evidence/`: raw evidence
  - [install-inventory.md](research/evidence/install-inventory.md): files, binaries, third-party licences
  - [help-topics.md](research/evidence/help-topics.md): all 411 contextual-help UI topics
  - [rest-api.md](research/evidence/rest-api.md): 258 REST endpoints and the data-model schemas
  - [preset-xml-vocabulary.md](research/evidence/preset-xml-vocabulary.md): serialized object-model vocabulary
  - [wire-patches.md](research/evidence/wire-patches.md): node-graph format, node set, port types
  - [pe-imports.md](research/evidence/pe-imports.md) · [rtti-classes.md](research/evidence/rtti-classes.md) · [strings-highlights.md](research/evidence/strings-highlights.md): binary-derived evidence (see the legal note)

## Plan — Palantir
- [01-architecture.md](plan/01-architecture.md): principles, threads, modules, render graph, param spec, stack options, open decisions
- [02-roadmap.md](plan/02-roadmap.md): milestones M0–M7
