# Procedencia — qué es nuestro y qué no (auditoría 26-12-2026)

Fuente de atribuciones: `~/strata-notas-rx9070xt/CREDITOS.md`. Esta ficha
comprueba con git qué parte de `kv-journal` es trabajo propio y cuál viene de
terceros. Comandos y salidas re-ejecutables solo en este ordenador, en el clon
local `~/Strata-upstream` (solo lectura): la rama `local/kvjournal-0236` no está
publicada ni en ningún remoto público, así que un lector externo no puede
re-ejecutarlos; la evidencia queda registrada aquí.

## Resumen

| Pieza | Autoría | Dónde está en `kv-journal` |
|---|---|---|
| Strata (motor, servidor, utilidades; base de la caché de conversación, ficheros de sesión, geometría, etc.) | Niko1221 y contribuidores de Strata (MIT) | Base de `src/internal/` (desde el 27-12-2026; antes `include/strata/`, renombrado por el objetivo B) y `src/conversation_*` |
| CacheKV (capa base de caché en disco, índice `STKVIX`, tests de disco persistentes) | kinoyu-ai, fork `Strata-CacheKV-kinoyu` (MIT, hereda la de Strata) | 299 líneas base de `conversation_disk.hpp`, 87 de `conversation_disk_index.hpp` (88 con la cabecera SPDX añadida en este repo), tests `conversation_disk/persistent/tiers` |
| Porteo del disco asíncrono con el cambio «esperar en vez de saltar» | kinoyu-ai (base) + estravagancia (porte y ajuste) | `conversation_disk_async.hpp` |
| **Journal KV** (diseño, cadena de segmentos, índice `STKVIX2`, restore multi-segmento, guardas, gates) | **estravagancia**, según `CREDITOS.md` y los commits de la rama | Añadidos sobre CacheKV en `conversation_disk.hpp` y `conversation_file.cpp`; tests `conversation_journal_test` |
| **Este proyecto standalone** (API pública, `DiskCache` pública, tests nuevos, ejemplo, sonda, CMake, docs, F2 y F4 locales) | **estravagancia / este proyecto** (MIT-0 lo nuevo) | `include/kv_journal/`, `src/kv_journal*`, `examples/`, `tools/`, `cmake/`, docs y tests nuevos |

## Comprobaciones (26-12-2026, `~/Strata-upstream` — clon local, solo este ordenador)

1. **La rama extraída**: `local/kvjournal-0236` en `a3f930bf8`. Su base oficial es
   `local/up14-base-0236` (`498e83443`, release 0.2.36 de Niko1221), que es
   ancestro de la rama (`git merge-base --is-ancestor ...` → sí).
2. **El journal no está en Strata oficial ni en la base**: `git grep 'journal-kv'`
   no devuelve nada en `local/up14-base-0236` ni en la etiqueta `v0.7.8`;
   `conversation_disk*` no existe en `v0.7.8` ni en `local/up14-base-0236`.
3. **Los commits del journal son de estravagancia**: en el rango
   `local/up14-base-0236..a3f930bf8` limitado a los ficheros del journal
   (`conversation_disk*.hpp`, `conversation_file.cpp`, `conversation_journal_test.cpp`),
   los 8 commits que tocan esos ficheros tienen autor `estravagancia` (0 de Niko1221).
4. **Separación CacheKV / journal**: la capa base de disco entra en `0a535fd1d`
   («WIP P1+P5 sobre v0.2.19 … CacheKV + IL-HIP», autor estravagancia en el
   árbol local, pero código original del fork de kinoyu-ai según `CREDITOS.md`).
   `diff 0a535fd1d..a3f930bf8` para los ficheros de disco da:
   - `conversation_disk.hpp`: +291 / −20 (journal sobre la base CacheKV de 299 líneas)
   - `conversation_disk_async.hpp`: +123 (fichero del porteo/ journal)
   - `conversation_file.cpp`: +41 / −14 (journal F1)
   - `conversation_journal_test.cpp`: +356 (nuevo, nuestro)
   - `conversation_disk_index.hpp`: idéntico al de CacheKV (sin cambios nuestros)
5. **Nuestros ficheros standalone no están en Strata**: `include/kv_journal/kv_journal.hpp`,
   `src/kv_journal.cpp`, los 7 `src/kv_journal_*_test.cpp`, `tools/chain_cost.cpp`,
   `tools/run-bench.sh`, `examples/roundtrip.cpp` y `docs/*` no existen en
   `a3f930bf8` (`git cat-file -e` → no existe).
6b. **Tras el renombre del objetivo B (27-12)**: las 15 cabeceras pasan de
   `include/strata/**` a `src/internal/**` y los namespaces de `strata::core` /
   `strata::kernels` / `strata::artifact` a `kv_journal::core` / `kv_journal::kernels`
   / `kv_journal::artifact`. La comparación byte a byte sigue siendo posible con el
   mismo método (`git diff` entre `a3f930bf8:<ruta antigua>` y la ruta nueva, con el
   renombrado como único delta esperado); su verificación de extremo a extremo es la
   matriz de lectura cruzada de `docs/OBJETIVO-B.md` §6 (mismos hashes en disco con
   `v0.1.3` y con la rama renombrada).
6. **Extracción fiel**: salvo la cabecera `SPDX-License-Identifier` añadida en
   el árbol de trabajo, 13 de 15 en `include/strata/` (rutas de la auditoría; desde el
   27-12 ese directorio es `src/internal/`, sin cambios de contenido) (más
   `conversation_file.cpp` y los 7 tests heredados) son idénticos byte a byte a
   `a3f930bf8`; solo `conversation_disk.hpp` y `conversation_disk_async.hpp`
   llevan cambios locales de este proyecto (F2 «no usar ≠ eliminar» y F4
   recuperación de transferencia), anotados en `NOTICE.md`.

## Límites de esta auditoría

- La autoría por git y la ausencia en Strata oficial demuestran que estos
  ficheros no salen de la base oficial de Strata; no prueban matemáticamente
  originalidad frente a cualquier otra fuente. Lo que sí se ha comprobado: no
  hay cabeceras ni código de LMCache/vLLM/SGLang ni de otros proyectos, y
  `CREDITOS.md` declara el Journal KV como trabajo propio sin procedencia
  externa.
- La capa base de disco **sí** procede del fork de kinoyu-ai (`CacheKV`), como
  dice `CREDITOS.md`; por eso queda atribuida en `NOTICE.md` y aquí.
- `LICENSE-MIT-0` (MIT-0) cubre el material nuevo de este proyecto; los ficheros
  extraídos llevan el aviso MIT de Strata (`LICENSES/Strata-MIT.txt`).
