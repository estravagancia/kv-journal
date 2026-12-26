# kv-journal — entorno

Biblioteca independiente extraída de `Strata-upstream` (journal KV). Estado, fases y
medidas: `docs/STATUS.md`; arquitectura: `docs/ARCHITECTURE.md`; API: `docs/API.md`;
changelog: `docs/CHANGELOG.md`. Tareas abiertas: `TODO.md`.

- Desarrollo **solo local**: sin remoto, sin push ni commit sin permiso explícito.
- Licencias: extraído de Strata = MIT (`LICENSES/Strata-MIT.txt`); material nuevo =
  MIT-0 (`LICENSE`); procedencia y cambios locales en `NOTICE.md`.
- Build/tests (CPU, sin GPU ni modelo):
  `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j$(nproc) && ctest --test-dir build --output-on-failure`
- La extracción base está en `~/Strata-upstream` rama `local/kvjournal-0236`;
  `Strata-upstream` ya tiene el journal funcionando integrado (no hace falta adaptador).
- Memoria propia: `.opencode/memory/` (grep-first; índice en `contexto-index.md`;
  skill local `memoria-workflow`).
