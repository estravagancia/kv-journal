# Estado — kv-journal

Foto: 27-12-2026. Publicado: `origin` =
[github.com/estravagancia/kv-journal](https://github.com/estravagancia/kv-journal)
(cuenta `estravagancia`; tags `v0.*`, serie actual `v0.3.x`, ver página de tags). Respaldo además en `backup` (bare en el
USB), que puede ir por detrás: comprobar y empujar tras cada hito. Commit y push
solo con permiso explícito del usuario.

## Fases

| Fase | Estado | Qué hay |
|------|--------|---------|
| F0 extracción | hecha | target `kv_journal` independiente del motor (`src/conversation_file.cpp` + cabeceras extraídas), CMake propio, licencias separadas. |
| F5 API pública | hecha | `include/kv_journal/kv_journal.hpp` con tipos propios; `write_snapshot`, `read_snapshot`, `merge_segments` y `DiskCache` (store, append de journal, best/find, erase/clear/guard, compactación con store). |
| F2 identidad/aislamiento | hecha (biblioteca) | `Options::name_space` aísla bajo `<root>/namespaces/<nombre>`; identidad aportada por el consumidor (`Identity` + `compatibility`); «no usar ≠ eliminar»: entradas de otra compatibilidad se omiten y se conservan en disco. |
| F3.1 coste de cadena | hecha | test funcional (`kv_journal_chain_test`) y medida con producción parada (`docs/measurements/2026-12-26-chain-restore.txt`). |
| Varias fronteras por entrada (P1-b) | **publicada en `v0.3.0`** (`fdd1ec9`) | `Snapshot::shared_prefixes`: el índice guarda longitudes de prefijos compartidos (8 B por frontera) con magias `STKVIX3`/`STKVIX4`; `Options::{max_shared_prefixes,min_shared_spacing}` las acotan; `best()` las usa y `merged_chain(..., to_rows=n)` restaura hasta una. Compatibilidad medida: un lector `v0.1.*` borra la entrada, `v0.2.*` la conserva → docs/PREFIX-REUSE.md §4ter. |
| Frontera compartida (P1-a) | hecha, **publicada en `v0.2.1`** | `Checkpoint::shared` marca el prefijo que comparten varias conversaciones (fin del system prompt, un documento con muchas preguntas) y `store`/`append` lo conservan en vez del checkpoint más profundo de una sola conversación. Sin cambio de formato; la marca no se escribe en disco. Diseño y lo que sigue abierto (P1-b, varias fronteras): `docs/PREFIX-REUSE.md`. |
| F4 recuperación tras caída | hecha (con caveat) | manifiesto durable en `async-pending` antes de los stage; `recover_staging()` en el open persistente valida todos los stage y compromete el delta o la imagen completa; incompleta → se descarta con log. No reanuda byte a byte un stage cortado. |
| Empaquetado | hecho | `cmake --install` instala **un único header público** (`kv_journal/kv_journal.hpp`; los de implementación viven en `src/internal/` y no se publican), `libkv_journal.a`, licencias y paquete CMake `kv_journal` (versión `0.3.0`); consumidor externo verificado con `find_package` contra ese único header. |
| Ejercicio de integración | 1–9 hechas (9 cerrada en verde el 27-12: `parked 79818 tokens in 13.0 s` → `restored … in 0.0 ms` en proceso nuevo → `79818 reused + 21 read in 2.75 s`; el stall de ~150k atribuido a la RAM del sistema) | consumo externo puro sobre Strata limpio v0.2.36/v0.2.44, cableado opcional `STRATA_KVJ_WIRING` en el ancla con smoke entre procesos, y servicio real como producción con ciclo aparcado→journal→reinicio→restaurado→reutilizado. Resumen y medidas en `docs/INTEGRATION-EXERCISE.md` (+ `.en`). Objetivo B (independencia de `strata::core`) abierto como proyecto aparte: **B0 y B1 hechos** (inventario y decisión en `docs/OBJETIVO-B.md`; renombre a
`kv_journal::{core,kernels,artifact}` con `src/internal/` privado —los headers de
implementación ya no se instalan— matriz de lectura cruzada con `v0.1.3` en verde y
**B3 verde**: el brazo del ancla compilado contra esta rama **sin** el aislamiento

`-Dstrata=kvjpkg_strata` restaura datos reales escritos por la librería anterior
(`79818 = 79811 reused + 7 read in 2575 ms`): la colisión con el motor está muerta.
Registro completo en `docs/OBJETIVO-B.md` §6; plan y fases en `~/.opencode/plan/2026-12-27-kv-journal-cierre-v0.2-y-objetivo-B.md`. |

## Pruebas

`cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j$(nproc)
&& ctest --test-dir build --output-on-failure` → **18/18** en CPU (~1 s), sin
GPU ni modelo.

- Originales: `kv_journal_api_test`, `kv_journal_disk_test`,
  `kv_journal_consumer_test`, `kv_journal_chain_test`,
  `kv_journal_namespace_test`, `kv_journal_keep_test`,
  `kv_journal_recovery_test`, `kv_journal_fault_test`,
  `kv_journal_chain_api_test`, `kv_journal_contracts_test`, `kv_journal_prefix_test`.
- Extraídas F0: `conversation_file_test`, `conversation_journal_test`,
  `conversation_disk_test`, `conversation_disk_async_test`,
  `conversation_persistent_test`, `conversation_tiers_test`,
  `session_save_reclaim_test`.

## Medida de coste (26-12, producción parada por el usuario)

Sonda `kv_journal_chain_cost` (base sembrada 4 MiB, 7 repeticiones, mediana de
leer cada segmento + `merge_segments`): 1 fichero 1,128 ms; 2 → 1,092 ms; 9 →
1,203 ms; 17 → 1,347 ms; 32 → 1,606 ms; imagen entera de 128 tokens → 1,278 ms.
La cadena completa cuesta +0,33 ms (~11 µs por segmento extra frente a la
imagen entera) y la guarda
actual (mitad de la base o 32 segmentos) acota el sobrecoste. Caveat: la API
pública materializa los buffers; el motor restaura con lectores respaldados por
fichero. Crudo en `docs/measurements/2026-12-26-chain-restore.txt`.

## Pendiente

- Hecho 26-12: gate limpio (build nuevo `/tmp/opencode/kv-clean-build-*` →
  14/14), benchmark reproducible (`tools/run-bench.sh`, `docs/BENCHMARK.md`),
  comparación honesta con LMCache/vLLM/SGLang (`docs/COMPARISON.md`) y README
  con límites medidos.
- Tras publicar (26-12): queda pendiente la prueba de compilación/ejecución por
  una persona o máquina externa — guionizada ya en `bash tools/external-check.sh`
  (`docs/EXTERNAL-TEST.md`). Nombre, licencia, remoto público y tag inicial
  `v0.1.0`, más tags `v0.1.*` por hito, `v0.2.0` (objetivo B), `v0.2.1` (la frontera
  compartida) y `v0.3.0` (varias fronteras por entrada): hechos.
  La versión del paquete CMake sigue al tag vigente (política registrada 26-12).
- La clave de identidad por argv/exe/entorno/GPU del motor queda fuera de este
  repo (la aporta el consumidor).
- Producción: el clon local `~/Strata-upstream` (solo este ordenador, rama no
  publicada) ya tiene el journal integrado en `local/kvjournal-0236`; este repo
  no necesita adaptador para Strata.

## Procedencia y explicación en claro

- `docs/PROVENANCE.md`: auditoría git de qué es nuestro (journal, API y tests
  nuevos) y qué viene de terceros (Strata de Niko1221 y contribuidores; base
  CacheKV de kinoyu-ai).
- `docs/QUE-APORTA.md`: qué aporta explicado sin tecnicismos, y qué no es
  (traducción sujeta al original: `docs/QUE-APORTA.en.md`).
