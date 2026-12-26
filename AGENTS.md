# kv-journal — entorno

Biblioteca independiente extraída de `Strata-upstream` (clon local solo de este PC,
sin rama publicada; journal KV). Estado, fases y
medidas: `docs/STATUS.md`; arquitectura: `docs/ARCHITECTURE.md`; API: `docs/API.md`;
changelog: `docs/CHANGELOG.md`. Tareas abiertas: `TODO.md`.

- Git: **sin remoto público**. commit y `push` **solo con permiso explícito del usuario** en esa
  conversación. Existe `backup`, un bare en el USB
  (`/run/media/estravagancia/7A02FEBF240AAFB5/strata-git/capa-home/kv-journal.git`): empujar
  ahí, como en los otros repos, solo cuando él lo pida. La memoria (`.opencode/`) está excluida
  de `.gitignore`: no se versiona.
- Licencias: extraído de Strata = MIT (`LICENSES/Strata-MIT.txt`); material nuevo =
  MIT-0 (`LICENSE-MIT-0`); procedencia y cambios locales en `NOTICE.md`.
- Build/tests (CPU, sin GPU ni modelo):
  `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j$(nproc) && ctest --test-dir build --output-on-failure`
- La extracción base está en `~/Strata-upstream` rama `local/kvjournal-0236`:
  clon local **solo en este ordenador**, sin remoto público ni rama publicada.
  `Strata-upstream` ya tiene el journal funcionando integrado (no hace falta adaptador).
- Memoria propia: `.opencode/memory/` (grep-first; índice en `contexto-index.md`;
  skill local `memoria-workflow`).
