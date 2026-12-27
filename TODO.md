# TODO — kv-journal

Publicado en `origin` (github.com/estravagancia/kv-journal) y respaldado en `backup`
(USB). commit y `push`, solo con permiso explícito del usuario en esa conversación.

## Hecho

- [x] Extraer el target F0 de `local/kvjournal-0236` (`a3f930bf8`, rama local,
      no accesible desde internet) a repo propio.
- [x] CMake independiente sin el motor ni `generate.cpp`.
- [x] `ctest` CPU: 14/14 tests pasan sin GPU ni modelo.
- [x] Licencias separadas: MIT-0 para material nuevo y MIT de Strata para lo extraído
      (`LICENSE-MIT-0`, `NOTICE.md`, `LICENSES/Strata-MIT.txt`).
- [x] `README.md` con estado, build y límites.

## Hecho: F5 — API pública

- [x] Definir tipos propios (`Token`, `ImageKey`, `KvLayer`, `Checkpoint`, `Snapshot`,
      `Identity`, `Status`) sin exponer `strata::core::*` en la superficie pública.
- [x] Exponer operaciones mínimas: crear/escribir y leer/validar (`write_snapshot`,
      `read_snapshot`), restaurar/merge (`merge_segments`) y caché en disco
      (`DiskCache`: `store`, `append`, `best`, `find`, `erase`, compactar con `store`).
- [x] Consumidor de prueba del flujo Strata con la API pública (`kv_journal_consumer_test`,
      solo CPU). No hace falta adaptador en Strata-upstream (clon local solo en
      este ordenador, rama no publicada): allí el journal ya funciona integrado
      desde `local/kvjournal-0236`.
- [x] Tests nuevos de la API pública; los 7 tests actuales siguen en verde (14/14).
- [x] Ejemplo compilable en `examples/roundtrip.cpp` y README.

## Después

- [x] F2 (biblioteca extraída): namespaces (`DiskCache::Options::name_space`,
      `kv_journal_namespace_test`), identidad por contenido aportada por el consumidor
      (`Identity` + `compatibility`), y «no usar ≠ eliminar»: una entrada de otra
      compatibilidad se omite y se deja intacta en disco, reservando su serial para no
      colisionar (`kv_journal_keep_test`). La clave por argv/exe/entorno/GPU del motor
      queda fuera de la biblioteca.
- [x] F3.1: funcional (`kv_journal_chain_test`) y medida con producción parada por el
      usuario (`docs/measurements/2026-12-26-chain-restore.txt`, sonda
      `tools/chain_cost.cpp`): base de 4 MiB, 7 repeticiones, mediana; 1 fichero 1,128 ms,
      2 ficheros 1,092 ms, 9 ficheros 1,203 ms, 17 ficheros 1,347 ms, 32 ficheros
      1,606 ms frente a 1,278 ms de una imagen entera con los mismos 128 tokens
      (+0,33 ms, ~11 µs por segmento extra frente a la imagen entera). La guarda actual (mitad de la base o 32
      segmentos) acota el sobrecoste; caveat: la API pública materializa los buffers y el
      motor restaura con lectores respaldados por fichero, así que el número es de la
      biblioteca, no del motor.
- [x] F4: recuperación tras caída de transferencias asíncronas (`staging_manifest` durable
      antes de los stage; `recover_staging()` en el open persistente valida todos los stage
      y compromete el delta journal o la imagen completa; si falta o falla un stage se
      descarta con log sin tocar entradas previas). Test `kv_journal_recovery_test` con
      `fork` + `_exit` (delta completo, imagen completa de dos stages, transferencia
      incompleta). Caveat: una transferencia cortada a mitad de un stage no se reanuda
      byte a byte (faltan los bytes en RAM); se descarta registrada.
- [x] Empaquetado/instalación: CMake 0.1.0 con `cmake --install` (cabeceras,
      `libkv_journal.a`, licencias y `kv_journalConfig.cmake`); consumidor externo
      verificado con `find_package(kv_journal REQUIRED)` en `/tmp/opencode/kv-consumer`.

## Respaldo antes de publicar

- [x] Gate `ctest` completo y reproducible en limpio: build Release nuevo en
      `/tmp/opencode/kv-clean-build-*` desde cero → **14/14** en ~0,84 s (26-12).
- [x] Benchmark reproducible documentado: `tools/run-bench.sh` + `docs/BENCHMARK.md`
      (mismo escenario sembrado, 7 reps, mediana/mín/máx, comprueba ventana sin motor
      y guarda entorno + crudo en `docs/measurements/`).
- [x] Comparación honesta con LMCache/vLLM/SGLang: `docs/COMPARISON.md`
      (fuentes fechadas, tabla de diferencias, qué aporta y qué no, sin mediciones
      end-to-end propias).
- [x] README con límites medidos: sección «Measured limits» (solo coste de
      restauración de la biblioteca; sin bandas de TTFT/throughput porque no se ha
      medido con motor/GPU).
- [x] Revisión pre-publicación de la documentación (26-12): sondas propias (ctest
      re-ejecutado, citas vLLM contra doc viva, cifras cruzadas), correcciones de
      exactitud, gancho al principio del README y traducción al inglés de
      QUE-APORTA (`docs/QUE-APORTA.en.md`).
- [ ] Prueba de compilación/ejecución por una persona o máquina externa.
      (Hecho localmente en prefijo limpio + consumidor en `/tmp/opencode/kv-consumer`;
      falta que lo haga alguien ajeno a este equipo.) Ya guionizado en un solo comando:
      `bash tools/external-check.sh` (clon limpio del repo público → build → `ctest` →
      install → consumidor externo `find_package` → store/append/cerrar/reabrir/verificar
      bytes), con log único para compartir. Ver `docs/EXTERNAL-TEST.md`.

## Publicación (hecha 26-12 con permiso explícito del usuario)

- [x] Nombre y licencia definitivos: `kv-journal`; dual estándar con `LICENSE` raíz
      (MIT-0 lo nuevo, MIT de Strata lo extraído) y SPDX por fichero.
- [x] Remoto público creado con `gh` como la cuenta `estravagancia` (no `-wq`):
      github.com/estravagancia/kv-journal.
- [x] Primer commit (`c1a2da3`) y commits locales posteriores de estado/gitignore/licencia.
- [x] Tag inicial `v0.1.0` (anotado) empujado; `refs/tags/v0.1.0 → 4b9a373` verificado
      con `ls-remote`.

## Endurecimiento del núcleo (26-12, tras auditoría externa)

- [x] Guarda anti-overflow en `store_journal` (`cells <= INT64_MAX - rb`).
- [x] `recover()` valida la extensión final común entre stages de una entrada v2.
- [x] Unificar `EINVAL` de fsync de carpeta entre índice y Publisher; costuras de
      inyección de fallos por paso en `disk_index::write`.
- [x] `kv_journal_fault_test`: las cuatro fronteras del commit del índice (`index_write`,
      fsync del temporal, rename, fsync de carpeta), entrada medio-publicada descartada
      entera, `EINVAL` de fsync de carpeta aceptado como en el Publisher, índice
      artesanal con extensiones encontradas rechazado. `ctest` 15/15.
- [x] README sección «Platform» (Linux requisito de persistencia; endianness;
      `dir_flush_unsupported`).

### Backlog v0.2 (aceptado como dirección, sin fecha)

- [x] Los 3 candidatos de bug del 27-12: cerrados el mismo día SIN tocar código —
      ninguno es bug (no reproducible / contrato `cvec` / metadatos opacos sin
      invariante, sonda con entradas reales del motor: `layer_hi=48` con 13 capas).
      Quedan fijados como contratos con test (`kv_journal_contracts_test`) y docs en
      `docs/API.md`; evidencia en `.opencode/memory/bugs.md`.

- [x] Guía de diseño: memorias de la versión de producción (kv-disk/journal, nov-2026):
      `docs/PRODUCTION-GUIDE.md` (fuentes: `~/Strata/.opencode/memory/decisiones.md`
      ADR-036/ADR-038 y `notas-forks-upstream.md`).

- [x] `disk_index::write` con estado publicado/durable como `Publisher::publish()`
      (`write_status`/`WriteStatus`; tras fallo de fsync de carpeta la entrada se
      conserva publicada, sin rollback de segmentos; test `kv_journal_fault_test`).
- [x] Cuarentena en lugar de `remove_all` para entradas con índice inválido
      (`recover()`: renombre a `quarantine-<serial>-<pid>`, omitido en aperturas
      siguientes; `remove_all` solo si el renombre falla).
- [x] Especificación independiente del formato STRSESS v1/v2 (`docs/STRSESS-FORMAT.md`)
      + lector de cabecera que no enlaza kv_journal (`tools/strsess_header_check.py`,
      probado sobre cabecera sintética).
- [ ] API de lectura por bloques/vistas (la ruta `stream_kv`+`pread` ya existe dentro;
      hoy `read_snapshot`/`merge_segments` materializan en `std::vector`).
- [x] Especificación de identidad recomendada para el consumidor (`docs/IDENTITY-SPEC.md`).
- [ ] Publicar la serie de parches de extracción o la rama base para que
      `docs/PROVENANCE.md` sea re-auditable desde fuera.

## Validación externa guionizada (hecha 26-12, a propuesta del revisor)

- [x] `tools/external-check.sh`: clon limpio del repo público en un ref (por defecto,
      último tag) → registro de OS/compilador/CMake/git + SHA probado → configure/build/
      `ctest` → install a prefijo de un solo uso → consumidor externo → único log para
      compartir (`external-check.log`).
- [x] `tools/external-consumer/`: proyecto CMake aparte, solo con encabezados públicos y
      `find_package(kv_journal CONFIG REQUIRED)`: store → append ×2 → close → reopen →
      descubrimiento → lectura y merge de la cadena (3+3 segmentos × 2 stages) →
      verificación de bytes; imprime `EXTERNAL-OK`.
- [x] `docs/EXTERNAL-TEST.md` (ES + EN) enlazada desde README; TODO y STATUS apuntan al
      comando único como forma de cerrar el único pendiente.
- [x] Endurecimiento del script por observación del revisor (tag `v0.1.3`):
      `KV_EXTERNAL_WORK` es una base segura (rechaza `/`, `.` y `$HOME`), el único
      `rm -rf` es sobre el subdirectorio dedicado, y un único `checkout --detach`.
      Sondeo propio en verde (negativas + pasada con último tag): NO sustituye el
      contraste externo, que sigue siendo el `[ ]` de arriba.

## Apertura de v0.2 y objetivo B (plan del 27-12, pendiente de ejecución)

Plan completo: `~/.opencode/plan/2026-12-27-kv-journal-cierre-v0.2-y-objetivo-B.md`.

- [x] Fase 11a — release `v0.2.0`: **HECHA 27-12**. `project(VERSION 0.2.0)`, entrada
      de publicación en `docs/CHANGELOG.md`, tag anotado `v0.2.0` (objeto `69b92dd`,
      commit `6a8c4be`) empujado a `origin` y `backup`. Sonda de la publicación: build
      Release limpio + `ctest` 17/17 + `cmake --install` con **un solo header** público y
      `PACKAGE_VERSION "0.2.0"`.
- [ ] Fase 11b — cierre del único `[ ]` histórico: validación por una máquina/persona
      ajena con `tools/external-check.sh` (el `TODO` y `docs/EXTERNAL-TEST.md` ya
      describen el comando único). Auto-sondeo propio con el tag publicado, 27-12: clone
      limpio de `origin` → `latest tag v0.2.0`, `SHA tested: 6a8c4be…`, `ctest` 17/17,
      instalador y consumidor `EXTERNAL-OK` (log `/tmp/opencode/kv-external-check/
      external-check.log`, Ubuntu 7.0.0-56, cmake 4.2.3, gcc 15.2). **No sustituye** el
      contraste externo: sigue siendo un `[ ]` hasta que lo corra otra persona/máquina.
- [x] B0 — inventario y decisión de formato: **hecho 27-12**, documento
      `docs/OBJETIVO-B.md` (22 símbolos internos referenciados de 15 cabeceras vendidas;
      solo 9 los necesita el adaptador; decisión: `namespace kv_journal::internal` +
      `include/kv_journal/internal/`, formato `STRSESS` v1/v2 sin cambios byte a byte,
      procedimiento de re-auditoría con el ancla `v0.2.36`).
- [x] Fase 12 B1 — renombre real: **hecho 27-12** (`git mv include/strata`, que quedó
      en `src/internal/`; namespaces `kv_journal::{core,kernels,artifact}`; los headers
      internos **no se instalan** — decisión del revisor, el prefijo publica un único
      header y el consumidor externo sigue en verde; `grep 'strata::core'` = 0; `ctest`
      17/17). Commits `47d9798` y siguiente. Detalle en `docs/OBJETIVO-B.md` §6.
- [x] Fase 12 B2 (parcial) — matriz de lectura cruzada `v0.1.3` ↔ rama B en las 4
      direcciones: `XVER-READ-OK` y **mismo hash de todos los ficheros**
      (`total=cf75faddb2292c28`); `strsess_header_check.py` OK sobre las 8 entradas v1
      reales del journal del ejercicio. Scratch: `/tmp/opencode/kvj-xver/` (fixture y
      programas; si se quiere conservar, mover a `tools/` como test formal).
- [x] Fase 12 B3 — prueba de valor: **HECHA 27-12** (ventana limpia 14:28). El brazo del
      ancla compilado contra la rama renombrada SIN aislamiento: `kvj_wire_test` verde
      sin aislar (antes: segfault), `pass1` restauró 79811 tokens escritos por la
      librería anterior (`79818 = 79811 reused + 7 read in 2575 ms`) y `pass2` tras
      reinicio `79839 = 79818 reused + 21 read in 2152 ms`. La colisión está muerta.
      Evidencia: `~/kv-journal-strata-integration/RESULT.md` §B3, `WIRING-DESIGN.md` §17.
- [ ] Prueba a 120k+ en una máquina con más RAM (acotada aquí por 62 GiB; la cota y la
      política de longitud máxima quedan documentadas en `docs/INTEGRATION-EXERCISE.md`).

- [ ] P1 — contrato de validación en la API (sugerencia del revisor, 27-12): separar
      nominalmente descubrimiento de validación. Hoy `best()` puede devolver una cadena
      aún sin validar y la puerta fail-closed está en `read_snapshot` (documentado en
      `docs/API.md` y hallazgo 2 del ejercicio). Opciones a evaluar: renombrar a
      `candidate()`/`find_candidate()`, o devolver un tipo que exija `read_snapshot` para
      obtener bytes. Criterio: ningún nombre deja al consumidor la duda de si los datos
      están validados. Matiz tras la sonda de prefijos (27-12): `Match` no arrastra
      bytes, así que el riesgo real es el nombre y la falta de una ruta de una sola
      llamada ya validada; añadir `restore()` (mejor candidato + `merged_chain`) cerraría
      el uso incorrecto sin romper nada (aditivo → `v0.2.1`), y renombrar a
      `best_candidate()` con `best()` como alias deprecado sería el paso siguiente.
- [ ] P1 — reutilización de prefijos compartidos: **mecanismo mal descrito y ya
      corregido con dos sondas** (27-12). Lo que hace el matcher: coincidencia parcial de
      prefijo, cruza conversaciones distintas (`conversation_disk.hpp:125-141`,
      `conversation_cache.hpp:434`). Lo que falta: el motor ya marca su prefijo compartido
      (raíz del system prompt con `--prompt-cache 6`/`--prompt-cache-root 2048`, o `pin=N`)
      y la ruta de ficheros de sesión **sí** lo prefiere al persistir
      (`conversation_file.cpp:1247-1262`), pero la ruta del **journal** elige solo el más
      profundo ignorando el pin (`conversation_disk.hpp:542-546`) y nuestra API pública no
      transporta la marca (`kv_journal.hpp:35-40`). Sonda: root `pinned` de 16 + periódico
      de 38 → en disco queda 38 y un chat nuevo que comparte 16 hace `tokens=0`
      (`/tmp/opencode/kvj-pin-probe.cpp`). Mismo código en el árbol de producción de esta
      caja (`~/Strata-upstream`), así que allí el reuso vive solo mientras vive el proceso.
       Dos pasos en `docs/PREFIX-REUSE.md`: **P1-a HECHA y PUBLICADA en `v0.2.1`**:
       `session_checkpoint` delega en `session_deepest_checkpoint` y `Checkpoint` gana el
       campo `shared` (aditivo, sin cambio de formato). `ctest` 18/18 con
       `kv_journal_prefix_test`; sonda `tools/pin_policy_probe.cpp` (antes `len=38`, chat
       nuevo `tokens=0`; ahora `len=16`, chat nuevo `tokens=16`). **P1-b HECHA y PUBLICADA
       en `v0.3.0` (`fdd1ec9`)**: `Snapshot::shared_prefixes` admite varias fronteras
       por entrada, guardadas como longitudes (8 B; cada una es prefijo de `live.ids`,
       que el indice ya guarda), con indice `STKVIX3` (solo fronteras) o `STKVIX4`
       (fronteras + cadena de journal); sin fronteras los bytes siguen siendo v1/v2
       (matriz `tools/xver` reproducida tras el cambio, `total=cf75faddb2292c28`).
       `Options::{max_shared_prefixes=16,min_shared_spacing=1024}` acotan al escribir
       (`normalise_shared`). Test ampliado `kv_journal_prefix_test` (18/18, caso journal
       incluido). Compatibilidad medida: un lector `v0.1.*` borra la entrada; `v0.2.*`
       la conserva en `quarantine-*` (docs/PREFIX-REUSE.md, seccion 4ter).
       Publicada `v0.3.0` y payoff hecho en ventana limpia (16:00): el adaptador copia
       `pinned` -> `shared` (`PINNED-OK`, HIP `rc=0`). Payoff en el motor medido (ventana
       limpia 16:57, brazo `latest` con `v0.3.0`): una conversacion NUEVA con el mismo
       system prompt arranca en la frontera compartida - `restored 120024 tokens from the
       journal` (la longitud del system, no los 120067 de la conversacion aparcada),
       primer token 34,6 s -> 6,3 s. Receta del motor: `strata_prefix` en la peticion
       (el ancla solo marca `pinned` con `pin=N`). Detalle en
       `~/kv-journal-strata-integration/RESULT.md`. Arte previo registrado en
       `~/Strata-upstream/.opencode/memory/archive/2026-12-e.md` (`ik_llama.cpp #3215`
       «lcp») y `archive/piezas/pieza4-kv-elastico.md`.
- [ ] P2 — política explícita de tamaño máximo de conversación en el cableado,
      dimensionada por RAM disponible y representación KV (no solo por presupuesto de
      disco): la cota medida de KV en frío es 26–34 KB/token (ojo: payload, no el pico
      del proceso — hay que sumarle copias temporales, buffers, índices y memoria del
      motor, ~60,5 GiB aquí), y el límite práctico en esta máquina fue
      la RAM (62 GiB), no el journal.
- [ ] P2 — registro de SHAs: toda medición del ejercicio va asociada al commit/tag del
      paquete que la produjo (registro ya hecho en `RESULT.md` §Fases; mantenerlo al día).
