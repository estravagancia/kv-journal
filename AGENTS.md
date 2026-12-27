# kv-journal — entorno

Biblioteca independiente extraída de `Strata-upstream` (clon local solo de este PC,
sin rama publicada; journal KV). Estado, fases y
medidas: `docs/STATUS.md`; arquitectura: `docs/ARCHITECTURE.md`; API: `docs/API.md`;
changelog: `docs/CHANGELOG.md`. Tareas abiertas: `TODO.md`.

- Git: **remoto público `origin` = github.com/estravagancia/kv-journal** (creado
  26-12-2026 con permiso explícito del usuario; tags `v0.*` (serie actual `v0.3.x`, ver
  página de tags). commit y `push` **solo
  con permiso explícito del usuario** en esa conversación. El `store` de credenciales
  global sirve la cuenta `estravagancia-wq` para github.com (403 en este repo): las
  credenciales de `estravagancia` se resuelven con el helper local
  `credential.https://github.com.helper` = `!gh auth git-credential`. Existe `backup`,
  un bare en el USB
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
