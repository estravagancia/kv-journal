# Changelog — kv-journal

Publicado: `origin` = github.com/estravagancia/kv-journal (tags `v0.*`, serie actual `v0.3.x`,
ver página de tags); respaldo en `backup` (bare del USB). Fechas 2026.

## 2026-12-27

### `v0.3.0` — publicado 2026-12-27

- **Varias fronteras por entrada (P1-b)**: `Snapshot::shared_prefixes` lista longitudes de
  prefijos compartidos con otras conversaciones; el índice guarda solo las longitudes
  (8 B por frontera, no un checkpoint). Magia nueva `STKVIX3` (fronteras sin cadena) y
  `STKVIX4` (fronteras + cadena de journal); sin fronteras los bytes siguen siendo v1/v2.
  `Options::max_shared_prefixes` (16) y `Options::min_shared_spacing` (1024) acotan qué
  fronteras se conservan, con aviso `shared prefixes trimmed N -> M`. `best()` las
  considera; se restauran con `merged_chain(..., to_rows=n)`. `append()` puede redeclararlas.
  Test ampliado `kv_journal_prefix_test` (18/18), con el caso de journal.
  **Compatibilidad**: un lector `v0.1.*` ante una entrada con fronteras la **borra**
  (`discard …`); `v0.2.*` la **conserva** en `quarantine-*`. Medido con una sonda compilada
  contra cada versión; detalle en `docs/PREFIX-REUSE.md` §4ter.

### Publicación `v0.2.1` (etiqueta anotada; solo aditivo: API y formato sin romper)

- **Frontera compartida respetada al aparcar (P1-a)**: `Checkpoint` tiene un campo
  nuevo, `shared` (aditivo, sin cambio de formato). Con él, `store()`/`append()`
  conservan esa frontera en vez del checkpoint más profundo de la conversación: es la
  que otra conversación puede reutilizar. Antes el journal se guardaba siempre el más
  profundo, que era el modo en que el prefijo compartido del motor (la raíz del system
  prompt, o `pin=N`) moría en la frontera RAM/disco. La marca no se persiste: lo que
  se persiste es la frontera que eligió. Test `kv_journal_prefix_test` (18/18);
  observación reproducible en `tools/prefix_probe.cpp` y
  `tools/pin_policy_probe.cpp`. Sigue abierto P1-b (varias fronteras por entrada).
- Las sondas de formato entre versiones pasan al repo: `tools/xver/`
  (`run.sh` monta la matriz de 4 direcciones y compara hashes de todos los ficheros).
  Reproducida tras el cambio: `XVER-MATRIX-OK`, los cuatro cruces con
  `total=cf75faddb2292c28`, el mismo hash que midió B2 con `v0.1.3`.

No entra en `v0.2.1`: P1-b (varias fronteras por entrada) sigue abierto y cambiaría el
formato del índice (`STKVIX3`), así que abriría `v0.3.0`. El campo nuevo no cambia ningún
byte del formato: la entrada que se escribe sigue siendo la misma, lo que cambia es **cuál**
de los checkpoints del consumidor se conserva.

### Publicación `v0.2.0` (etiqueta anotada; cambio roto solo en lo interno, ninguno en la API pública)

Qué incluye respecto a `v0.1.3`:

- **Objetivo B (cambio roto, interno)**: las 15 cabeceras vendidas pasan de
  `include/strata/**` a `src/internal/**` y sus namespaces de `strata::{core,kernels,
  artifact}` a `kv_journal::{core,kernels,artifact}`. Los headers de implementación
  **dejaron de instalarse**: el paquete publica un solo header,
  `include/kv_journal/kv_journal.hpp`. La API pública no cambia (ya era `namespace
  kv_journal` con pimpl y sin includes internos): un consumidor que solo use
  `kv_journal::` no toca nada; quien compilaba con el truco de aislamiento
  `-Dstrata=… -fvisibility=hidden` puede **quitarlo** (verificado: el brazo del ancla
  restaura datos reales escritos por la versión anterior sin ese truco).
- **API de cadena de lectura**: `read_chain`/`merged_chain` (tratan igual entradas v1 y
  v2; `to_rows` recorta filas enteras), con `kv_journal_chain_api_test`.
- **Endurecimiento del índice y recuperación**: índice publicado/durable
  (`disk_index::write_status`/`WriteStatus`); `recover()` conserva en disco las entradas
  de otra compatibilidad en vez de borrarlas; manifiesto durable `KVJPMAN1` +
  `recover_staging()` para transferencias asíncronas interrumpidas.
- **Contratos y guías**: `docs/PRODUCTION-GUIDE.md`, `docs/STRSESS-FORMAT.md`,
  `docs/IDENTITY-SPEC.md`; contratos de `best()`/`cvec`/rango de capas fijados por test.
- **Formato en disco sin cambios**: `STRSESS` v1/v2 byte a byte, verificado con matriz
  cruzada `v0.1.3` ↔ `v0.2.0` en las cuatro direcciones (hashes idénticos de todos los
  ficheros) y con el lector independiente `tools/strsess_header_check.py` sobre entradas
  reales de 1,19–2,74 GB.

Pendiente declarado en la publicación: la **validación por una máquina/persona ajena**
(`bash tools/external-check.sh`, `docs/EXTERNAL-TEST.md`) sigue abierta; el auto-sondeo
propio está en verde pero no la sustituye.

### Objetivo B (B1): renombre de la implementación heredada y headers privados

- Las 15 cabeceras vendidas pasan de `include/strata/**` a `src/internal/**` y los
  namespaces `strata::{core,kernels,artifact}` a `kv_journal::{core,kernels,artifact}`
  (`git mv` + renombrado, historia preservada). Cero coincidencias de
  `strata::core`/`include/strata` en `include src tools examples cmake`.
- Los headers de implementación **dejaron de instalarse** (sugerencia del revisor
  externo, aceptada): el paquete publica un único header, `kv_journal/kv_journal.hpp`.
  Sonda: `cmake --install` → 1 fichero en `<pfx>/include`; el consumidor externo
  enlaza solo contra ese prefijo e imprime `EXTERNAL-OK`.
- Matriz de lectura cruzada `v0.1.3` ↔ rama renombrada en las 4 direcciones: lectura
  OK y **hash idéntico de todos los ficheros en disco** (`total=cf75faddb2292c28`):
  el renombre no cambia un byte. `strsess_header_check.py` OK sobre las 8 entradas v1
  reales del journal del ejercicio (1,19–2,74 GB).
- `docs/OBJETIVO-B.md` §6 registra el estado; `NOTICE.md` y `docs/PROVENANCE.md`
  actualizan rutas y el método de re-auditoría tras el renombre; `docs/API.md` anota
  por sonda propia que `best()` exige consulta estrictamente más larga que el prefijo.
- Sin cambios de comportamiento: `ctest` 17/17.
- **B3 (prueba de valor, 27-12 ventana limpia 14:28)**: el brazo del ancla `v0.2.36`
  cableado compilado contra esta rama **sin** `-Dstrata=kvjpkg_strata` ni
  `-fvisibility=hidden` queda verde: `kvj_wire_test` sin aislar (con `v0.1.3` sin
  aislar dava segfault), `pass1` restaura 79811 tokens escritos por la librería anterior
  (`79818 = 79811 reused + 7 read in 2575 ms`) y `pass2` tras reinicio
  (`79839 = 79818 reused + 21 read in 2152 ms`), sin ninguna firma de fallo en el log.
  La colisión de encabezados con el motor está muerta para un consumidor real.
  Evidencia: `~/kv-journal-strata-integration/RESULT.md` §«Objetivo B / B3» y
  `WIRING-DESIGN.md` §17 (fuera de este repo).

### Contratos fijados (rama local `v0.2-dev`, sin publicar)

- Los 3 candidatos de bug documentados al validar la integración resultaron no ser
  bugs (evidencia en `.opencode/memory/bugs.md`): uno no reproducible, otro es el
  contrato de `cvec` en `best()` (debe coincidir con el `Snapshot.cvec` de guardado),
  y el tercero no tiene invariante que rechazar — `layer_lo`/`layer_hi` son metadatos
  opacos que la biblioteca transporta sin contrastar con `kv.size()` (sondeo con
  entradas reales del motor: rango 0–48 con 13 capas).
- Test nuevo `kv_journal_contracts_test` fija ambos comportamientos; `docs/API.md`
  los documenta en `Snapshot` y `best()`. `ctest`: 16/16.
- Herramienta `tools/store_big_cost.cpp` (medida de `store()` de imagen grande,
  raw en `docs/measurements/2026-12-27-store-large-image.txt`) añadida al build
  como `kv_journal_store_big_cost`.

## 2026-12-26

### Semilla del repositorio (F0)

- Extracción del target F0 de `Strata-upstream` rama `local/kvjournal-0236`
  (commit `a3f930bf8`; rama local, no accesible desde internet) a
  `~/kv-journal`: `include/strata/`,
  `src/conversation_file.cpp`, 7 tests CPU heredados, CMake independiente.
- Licencias: `LICENSE-MIT-0` MIT-0 para material nuevo; `LICENSES/Strata-MIT.txt`
  para lo extraído; `NOTICE.md` con procedencia.
- `ctest`: 7/7.

### API pública y DiskCache (F5 parcial)

- `include/kv_journal/kv_journal.hpp`: tipos propios (`Token`, `ImageKey`,
  `KvLayer`, `Checkpoint`, `Snapshot`, `Identity`, `Error`, `Status`) y
  operaciones `write_snapshot`, `read_snapshot`, `merge_segments`; ejemplo
  `examples/roundtrip.cpp`; test `kv_journal_api_test`. `ctest`: 8/8.
- `DiskCache`: `open`/`close`, `store`, `append` (journal), `best`, `find`,
  `segment_path`, `touch`, `erase`, `clear`, `guard`/`unguard`; compactación
  mediante un `store` completo extendido. Test `kv_journal_disk_test`;
  `ctest`: 9/9.
- Fallos corregidos durante el desarrollo: `close()` era privado (se cierra
  reiniciando el `Impl`); consulta `best` con imágenes vacías no emparejaba;
  el presupuesto del delta superaba la mitad de la base; la consulta de prefijo
  debe ser estrictamente más larga que lo cacheado; `optional` comparado con
  `nullptr`.

### Consumidor de prueba de flujo Strata

- `src/kv_journal_consumer_test.cpp`: caché persistente de dos stages, base,
  appends hasta la guarda de compactación, restauración leyendo y fusionando la
  cadena en disco, reinicio y compactación por `store` completo.
- Fallos corregidos: el delta de stage no se añadía a `stage_images`; mensaje
  real de la guarda (`journal base entry cannot be extended`); tamaño de
  `estimate` insuficiente para dos stages. `ctest`: 10/10.

### Cadena máxima y solape (F3.1 funcional)

- `src/kv_journal_chain_test.cpp`: 31 deltas + base = tope de 32 segmentos,
  rechazo del 32.º delta sin cambiar estado, restauración y merge de los 32
  ficheros con datos sembrados, y solape de página (gana el segmento posterior).
- Fallos corregidos: el tope incluye la base (31 deltas, no 32); expectativa
  del solape invertida (el delta nuevo re-cubre la página previa). `ctest`: 11/11.

### Namespaces (F2 parcial)

- `DiskCache::Options::name_space`: caché aislada en
  `<root>/namespaces/<nombre>` con lock, índice y entradas propios; nombres
  inválidos rechazados. Test `kv_journal_namespace_test` con dos brazos de
  compatibilidad distinta sin descartarse mutuamente. `ctest`: 12/12.

### Medida de coste de cadena (F3.1)

- Sonda `tools/chain_cost.cpp` (`kv_journal_chain_cost`), ejecutada con
  producción parada por el usuario (sin engine residente; comprobado con
  `pgrep`; 56 GiB libres en `free`).
- Resultado (base sembrada 4 MiB, mediana de 7): 1 fichero 1,128 ms; 2 →
  1,092; 9 → 1,203; 17 → 1,347; 32 → 1,606; imagen entera equivalente 1,278 ms.
- Crudo y caveat en `docs/measurements/2026-12-26-chain-restore.txt`.
- `ctest`: 12/12.

### «No usar ≠ eliminar» (F2 completado en la biblioteca)

- `include/strata/core/conversation_disk.hpp::recover()`: las entradas de otra
  compatibilidad ya no se borran; se omiten, se quedan en disco y su serial se
  reserva desde el nombre del directorio para evitar colisiones.
- Test `kv_journal_keep_test` (dos builds, entrada conservada y recuperable al
  reabrir el build original). Fallo corregido: tipo de `std::max`.
  `ctest`: 13/13.
- `NOTICE.md` anota la modificación local sobre el fichero extraído.

### F4 — recuperación tras caída de transferencias asíncronas

- `conversation_disk_async.hpp`: antes de lanzar el worker se escribe de forma
  durable `async-pending/manifest.bin` (`staging_manifest`, magic `KVJPMAN1`,
  checksum, operación journal/whole, `base_serial`, `from_tokens`, `rows`,
  identidad `{model,config}`, número de stages).
- `conversation_disk.hpp`: `open()` persistente ya no borra `async-pending`;
  `recover_staging()` valida el manifiesto y lee cada stage con
  `session_file_read` (identidad, tamaño y payload completos), comprueba que los
  stages coinciden en ids/imágenes/geometría/cvec, y compromete con el camino
  normal (`store_journal` o `store`) con renombres atómicos. Un manifiesto
  corrupto o un stage ausente/inválido se descarta con línea de log sin tocar
  las entradas previas. `recover()` ignora `async-pending`.
- Test `kv_journal_recovery_test` con procesos hijos y `_exit` (sin
  destructores): delta journal completo → recuperado como cadena de 2 segmentos
  y merge verificado; imagen completa de dos stages → recuperada y sustituye a
  la entrada anterior; transferencia cortada en el stage 1 (`phase` de
  `session_file_write`) → descartada y entrada previa intacta.
- Caveat documentado: una transferencia cortada a mitad de un stage no se
  reanuda byte a byte (los bytes estaban en RAM); se descarta con log.
- `ctest`: 14/14.

### Documentación y empaquetado

- Documentos: `docs/ARCHITECTURE.md`, `docs/API.md`, `docs/STATUS.md`,
  `docs/CHANGELOG.md`.
- CMake: versión 0.1.0, `cmake --install` (cabeceras, biblioteca, licencias y
  paquete CMake `kv_journal` con `find_dependency(Threads)`).
- Verificado con un consumidor externo en `/tmp/opencode/kv-consumer`:
  `find_package(kv_journal REQUIRED)` + `kv_journal::kv_journal` compila y
  ejecuta `roundtrip` (348 bytes, 4 tokens).
- Memoria persistente del proyecto sembrada en `.opencode/memory/`.
- Modificaciones locales anotadas en `NOTICE.md`: `conversation_disk.hpp`
  (skip-not-delete y recuperación de staging) y `conversation_disk_async.hpp`
  (manifiesto durable).

### Preparación de publicación (26-12)

- Gate limpio: build Release desde cero en `/tmp/opencode/kv-clean-build-*`,
  `ctest`: 14/14 en ~0,84 s.
- `tools/run-bench.sh` + `docs/BENCHMARK.md`: benchmark reproducible de coste
  de cadena (comprueba que no hay motor residente, compila el objetivo de la
  sonda, guarda entorno y crudo).
- `docs/COMPARISON.md`: comparación honesta con LMCache, vLLM APC y SGLang
  HiCache, con fuentes fechadas y sin mediciones end-to-end propias.
- README: sección «Measured limits».
- Queda pendiente la prueba de compilación/ejecución por una persona o máquina
  externa; nombre/licencia, remoto y primer commit siguen pausados.

### Atribuciones (26-12)

- `NOTICE.md` y README actualizados con las atribuciones de `CREDITOS.md` de
  `strata-notas-rx9070xt`: Strata = MIT, © Niko1221 y contribuidores (URL);
  Journal KV = obra original del autor de las notas (`estravagancia`), sin
  procedencia externa; extracción desde `local/kvjournal-0236`
  (`a3f930bf8`; rama local, no accesible desde internet); sin código de
  LMCache/vLLM/SGLang.
- `LICENSE-MIT-0` (MIT-0) nombra a `estravagancia and the kv-journal contributors`.

### Auditoría de procedencia y explicación no técnica (26-12)

- Revisado `CREDITOS.md` contra git (`~/Strata-upstream`): el journal no está en
  Strata oficial (`v0.7.8`) ni en la base (`local/up14-base-0236`); los commits
  del journal son todos de `estravagancia`; los ficheros standalone de este repo
  no existen en Strata.
- Corregida la atribución omitida: la capa base de disco es del fork de
  **kinoyu-ai** (`CacheKV`, MIT); `NOTICE.md` y README ahora lo citan. El
  journal (291+/20− en `conversation_disk.hpp`, 41+/14− en `conversation_file.cpp`,
  etc.) es nuestro.
- Añadidos `docs/PROVENANCE.md` (comandos y cifras re-auditables) y
  `docs/QUE-APORTA.md` (explicación en claro para no técnicos, con lo que no es).

### Revisión pre-publicación (26-12)

- Comprobación estricta de la documentación con sondas propias: build Release
  nuevo en `/tmp/opencode/kv-review-build` → `ctest` 14/14 (0,80 s); hardware
  citado verificado (`/proc/cpuinfo`: Ryzen 7 9800X3D); citas de la doc de
  vLLM APC verificadas contra la página viva (26-12); las cifras de coste
  cuadran en las 8 apariciones contra el crudo de `docs/measurements/`.
- Corregidos: estado git obsoleto en `docs/STATUS.md` y `TODO.md` (la foto
  decía 3 commits y backup sincronizado; se retira el conte para que no
  caduque); quitada la cifra `ctest: 13/13` de la entrada «Documentación y
  empaquetado» (contradecía el 14/14 de la entrada anterior y el orden real
  no es verificable); «0,33 milésimas» → «0,33 milisegundos (≈11 µs por hoja
  extra)» en QUE-APORTA.
- Avisos «clon local solo de este PC / no accesible desde internet» en todas
  las menciones a `Strata-upstream` y `local/kvjournal-0236`.
- README: sección de gancho al principio («A memory notebook for local AI
  conversations») con enlace a la explicación en claro y a COMPARISON.
- Añadida `docs/QUE-APORTA.en.md` (traducción al inglés sujeta al original
  en español), enlazada desde README y QUE-APORTA.
- Añadido `LICENSE` raíz: resumen de las dos licencias (MIT-0 lo nuevo, MIT
  de Strata lo extraído); cada fichero fuente lleva ya su cabecera SPDX
  (verificado: 35/35 con cabecera, 23 `MIT` y 12 `MIT-0`).

### Publicación (26-12)

- Con permiso explícito del usuario («publica»): repo público creado con `gh`
  como la cuenta `estravagancia` → https://github.com/estravagancia/kv-journal ;
  `main` empujada (`4b9a373`) y tag anotado `v0.1.0` (objeto `af9209f` →
  `4b9a373`). Verificado con `git ls-remote origin`.
- Tropiezo de credenciales registrado: `git push` pelado usaba la cuenta
  `estravagancia-wq` del `store` global (403, ambos usuarios son del usuario);
  resuelto con config local `credential.https://github.com.helper` = `""` +
  `!gh auth git-credential` (ADR-007 en la memoria).

### Endurecimiento del núcleo (26-12, tras auditoría externa de código)

- Auditoría externa de `kv_journal.cpp`, `conversation_file.cpp`,
  `conversation_disk.hpp` y `conversation_disk_index.hpp` verificada línea a
  línea contra el fuente. Aceptados e implementados cuatro puntos:
- Guarda anti-desbordamiento en `store_journal` (`cells <= INT64_MAX - rb`
  antes de las sumas de continuidad): un `cells` extremo dejaba la suma en
  UB estricto, inalcanzable por presupuesto pero corregido por corrección ISO.
- El lector `recover()` valida ahora que todas las cadenas de una entrada v2
  terminan en la misma extensión («journal stages disagree on the extent»);
  hasta ahora esa invariante solo la imponía el escritor.
- `disk_index` unifica con el Publisher de ficheros: `fsync` de carpeta que
  devuelve `EINVAL` se tolera y se documenta, no lanza; y hay costuras de
  inyección de fallos por paso (`index_write`, `index_flush`, `index_rename`,
  `index_dir_flush`), como `injected(fault, …)` del Publisher.
- Test nuevo `kv_journal_fault_test` (15/15 en conjunto) cubre las fronteras
  del commit del índice: fallo en el fsync del temporal o en el rename → el
  índice viejo manda, sin temporales sueltos; `EINVAL` de carpeta → el commit
  queda; `EIO` tras el rename → la entrada se descarta entera y el siguiente
  `open` la ve fuera (nunca cadena mezclada); plus el índice v2 artesanal con
  extensiones encontradas (rechazado) y su gemelo conforme (aceptado).
- README: sección «Platform» — la persistencia requiere Linux (`open` falla
  fuera con un error explícito; índice y recuperación bajo `#ifdef`),
  little-endian IEEE-754 por `static_assert`, y la política de
  `dir_flush_unsupported`. Fuera de Linux no se compila en este proyecto.
- Registrado como límite conocido para v0.2 (no implementado ahora):
  distinguir publicado/durable en `disk_index::write` como hace
  `Publisher::publish()`; tras un `EIO` de fsync de carpeta el estado actual
  es fail-safe (la entrada se descarta entera al reabrir), pero la
  distinción evitaría ese descarte.

### Alcance de pruebas y redacción de garantías (26-12, segunda lectura del revisor)

- `kv_journal_fault_test` ampliado con la frontera que faltaba: `index_write`
  (fallo al escribir el índice → el viejo manda byte a byte, sin temporales,
  la cadena reabre intacta). Las cuatro costuras quedan ejercitadas.
- `docs/API.md`: el estado dice lo que es (repo y tags publicados, validación
  externa pendiente, sin garantías de compatibilidad hasta una 1.0 declarada);
  retirada la frase obsoleta «primera API estable en local».
- `docs/ARCHITECTURE.md`: sustituida la promesa «ante cualquier fallo la
  cadena anterior queda intacta» por la política real y testada: antes del
  rename, intacta; tras el rename con fsync de carpeta fallido, descarte
  completo fail-closed (nunca cadena mezclada); publicado/durable en v0.2.
- Alineación bilingüe con lo anterior: el punto 4 de `QUE-APORTA.md` (ES
  autoritativo) y su espejo en `QUE-APORTA.en.md` explican ahora el descarte
  conservador y que las fronteras de fallo están probadas; el gancho del
  README dice lo propio en inglés y enlaza los dos tests que lo demuestran.

### Validación externa guionizada (26-12, a propuesta del revisor)

- Añadidos `tools/external-check.sh` (clon limpio del repo público en un ref →
  versiones de OS/compilador/CMake/git + SHA probado → configure/build/`ctest` →
  install a prefijo de un solo uso → consumidor externo solo con encabezados
  públicos y `find_package` → log único para compartir) y
  `tools/external-consumer/` (store → append → close → reopen → descubrimiento →
  lectura y merge de la cadena → verificación de bytes; imprime `EXTERNAL-OK`).
- Añadido `docs/EXTERNAL-TEST.md` (ES + EN) y enlazado desde README; TODO y
  STATUS apuntan ahora al comando único para cerrar el único pendiente.
- Sondeo local del flujo completo (no sustituye el contraste externo): véase el
  registro de la sesión; el script se prueba a sí mismo clonando de GitHub, así
  que la primera pasada útil usa una ref que lo incluya (`main`).
- Endurecimiento del script (semana de revisión externa): `KV_EXTERNAL_WORK` es
  ahora una BASE y el único `rm -rf` es sobre su subdirectorio dedicado
  `kv-external-check/`; se rechaza `/`, `.` y `$HOME`; y el checkout redundante
  se sustituye por un único `checkout --detach "$REF"`. Sondeo: negativas y
  pasada completa con ref por defecto (último tag) en verde.
- Tags creados por hito y no consignados en las entradas anteriores (histórico
  auditable con `git tag -n`): `v0.1.2`→`308e8c2` (herramientas de validación
  externa), `v0.1.3`→`10693d1c` (endurecimiento del script). Ninguno cambió la
  biblioteca.
- Alineación de la versión del paquete (26-12, auditoría de consistencia de
  docs): `project(VERSION 0.1.0)` (fijada en ADR-005, anterior a la publicación)
  quedaba por debajo de los tags; la política ahora registrada es que la versión
  del paquete CMake sigue al tag vigente. Motivo:
  `find_package(kv_journal 0.1.3)` tras ver el tag `v0.1.3` debería funcionar;
  la alternativa (versión solo para el código de librería) rompe la convención
  tag=paquete. Como `v0.1.3` apuntaba a un árbol con 0.1.0, se REDIRIGE el tag
  (re-anotado) sobre un commit con `project(VERSION 0.1.3)`; su objeto previo
  (`464483db`→`10693d1c`) queda sustituido y su contenido está incluido en el
  nuevo (no se pierde nada: solo se suman docs y la alineación). No se crea
  `v0.1.4`. Sin cambios de código en `include/` ni `src/`; suite re-ejecutada.
- Posicionamiento integrado (formulación de k1, valorada exacta contra el repo):
  sección renombrada «Para quién es, y para quién no» en `QUE-APORTA.md` (ES
  autoritativo) con la línea de «para quién no» (dependencia lista para
  producción con números reproducibles en tu hardware: no ofrecidos y apuntando
  a Measured limits/BENCHMARK/EXTERNAL-TEST); espejo EN idéntico en secciones y
  viñetas; README amplía su «What it is not» con lo propio y enlaza la
  posición completa. Los dos bullets útiles previos se conservan.

## 2026-12-27

### Ejercicio de integración (consumo externo documentado)

- Ejercicio «kv-journal en un Strata limpio» (espacio fuera del repo
  `~/kv-journal-strata-integration/`, plan y logs allí): las 7 fases en verde —
  install en prefijo + `find_package`, adaptador campo a campo sin acoplamientos
  de API, flujo completo con tipos del engine, recuperación 5/5, medidas y
  portabilidad a `v0.2.44` (adaptador sin cambios).
- Resumen publicado en `docs/INTEGRATION-EXERCISE.md` (ES autoritativo) con espejo
  `docs/INTEGRATION-EXERCISE.en.md`: tabla de fases, medidas de ventana limpia
  (escritura por turno ~24× menor y ~40× más rápida; restauración de cadena ~3,6×
  más lenta; caveat de geometría sintética), invasividad (1 módulo CMake OFF por
  defecto + 1 línea) y tres hallazgos para v0.2 (colisión de nombres publicada
  `strata/core/*`, contrato de corrupción «validated on reuse», política de delta
  ≤ media de la base).
- Sin cambios de código en `include/` ni `src/`.

### Documentación: ejercicio de integración, fases 8–9 (mismo día, continuación; solo docs)

- `docs/INTEGRATION-EXERCISE.md` (+ `.en`) y fila en `docs/STATUS.md`: se añaden la
  fase 8 (módulo de cableado opcional `STRATA_KVJ_WIRING` en el ancla, smoke entre
  procesos: `parked 82 tokens in 73.8 ms` → proceso nuevo `restored 82 tokens from
  the journal`) y la fase 9 EN CURSO (el ancla cableada sirviendo como producción
  real: aparcado de 38.330 tokens → 1,29 GB en el almacén del paquete; `restored`
  al arrancar procesos nuevos; petición siguiente `59588 reused` de 59.613; y un
  cuelgue sin atribuir al aparcar ~150k tokens).
- Nuevos hallazgos para v0.2 en esos docs: #4 `Entry.chain` vacía en entradas v1 —
  en uso real la ruta dominante de escritura es el `store()` completo, así que es
  caso primario, no límite; #5 cota de tamaño por entrada (≈33,8 KB/token con KV
  int8 en esa máquina: dimensionar presupuestos a partir de la tasa propia).
- Sin cambios en la librería: versión y API siguen en `v0.1.3`. Pruebas: 15/15 en
  la última ejecución documentada (26-12, `docs/STATUS.md` §Pruebas); hoy no se ha
  vuelto a compilar nada (solo docs) — lo dice la ausencia de cambios en `src/`,
  no una ejecución de hoy.
- El plan para v0.2 prioriza `chain`/`stages()` tras la experiencia de la fase 9.

### Documentación: fase 9, día 2 (27-12 tarde; solo docs)

- `docs/INTEGRATION-EXERCISE.md` (+ `.en`): subsección «Día 2» en Vida real:
  aparcado de 79.388 tokens en 3,9 s; restauración entre procesos (`restored 79388
  from the journal in 0.1 ms` + carga al motor 90 ms; `86526 = 79388 reused + 7138
  read in 5131 ms`, ~21 s ahorrados); el journal salvó el reintento tras el
  autoaborto del motor a 88k. Dos límites comprobados en fuente: el motor restaura
  primero desde su RAM (el journal solo gana donde la RAM se pierde: reinicio o
  crash) y el match es todo-o-nada del prefijo completo (`conversation_prefix`).
- Hallazgo 4 ampliado: las fronteras de la cadena son lo único que habilitaría el
  reuso de prefijos compartidos entre conversaciones distintas. Hallazgo 5
  corregido a RANGO 26–34 KB/token (25,7 en la entrada de 79.388 vs 33,8 en la de
  38.330; misma máquina y cuantización).
- `docs/STATUS.md`: fase 9 a «funcionalmente cerrada». Sin cambios de código:
  versión y API siguen en `v0.1.3`.

### Apertura v0.2: API pública de cadena y endurecimiento (27-12, commit `01f1ad8`)

- `read_chain`/`merged_chain` en `include/kv_journal/kv_journal.hpp` y
  `src/kv_journal.cpp`: lectura de los segmentos de una entrada por stage
  (base primero, luego deltas) y restauración fusionada como imagen completa,
  con recorte opcional por filas completas (`to_rows`; `pooled` a
  `to_rows / page_size` filas del indexador, invariante
  `page_size == idx_block`). Documentado en `docs/API.md`.
- Test nuevo `kv_journal_chain_api_test` (17/17). El fallo inicial
  (`journal base entry cannot be extended`) era del escenario del test
  (delta de 8 tokens igual que la base, contra la guarda de la mitad de la
  base); corregido con la receta del test hermano (base acolchada y
  `estimate` honesto). Bug real corregido en `clip_image_rows` (recortaba
  `pooled` como filas KV en vez de filas del indexador).
- Endurecimiento v0.2 (cambios sin commitear al cierre de esta entrada):
  `disk_index::write_status`/`WriteStatus` (publicado/durable, como
  `Publisher::publish()`); `recover()` cuarentena en vez de `remove_all`;
  `docs/PRODUCTION-GUIDE.md`, `docs/STRSESS-FORMAT.md` +
  `tools/strsess_header_check.py`, `docs/IDENTITY-SPEC.md`; bench con
  producción residente ~2,8 GB/s en
  `docs/measurements/2026-12-27-store-large-image-production-resident.txt`.
  `backup` (USB) empujado a `01f1ad8`.

### Objetivo B (B0): inventario de la dependencia `strata::core` y decisión de formato

- `docs/OBJETIVO-B.md`: superficie medida (15 cabeceras vendidas en
  `include/strata/**`; 22 símbolos referenciados desde `src/`+tests, de los que solo 9
  necesita el adaptador; la API pública ya es limpia por pimpl), decisión de namespace
  (`kv_journal::internal`) y de rutas (`include/kv_journal/internal/`), formato
  `STRSESS` v1/v2 sin cambios, mecánica y criterios de aceptación (incluida la prueba de
  valor: el brazo del ancla compilando **sin** `-Dstrata=kvjpkg_strata`).
- Matiz del revisor incorporada en `docs/INTEGRATION-EXERCISE.md` y `TODO.md`: la cota
  26–34 KB/token es el KV en frío (payload), no el pico del proceso.
- Revisión externa: el hallazgo de `chain` v1 queda retirado (resuelto con
  `read_chain`); sigue abierto el reuso de prefijos y el contrato de `best()`.

### Fase 9 del ejercicio de integración: A/B de restauración cerrado en verde

- Con el paquete `332591c` instalado y el motor del ancla re-enlazado con el wiring
  (fix de entorno `libxml2.so.2` en el espacio del ejercicio), el ciclo completo
  quedó probado en ventana limpia con modelo real: `parked 79818 tokens in 13041.3 ms`
  (1.809.908.384 B, ≈22,7 KB/token) → proceso nuevo `restored 79818 tokens from the
  journal in 0.0 ms` + `(live) in 72.5 ms` → `prompt 79839 = 79818 reused + 21 read
  in 2751 ms`.
- Atribución del cuelgue de ~150k: dos sondas (2048 rechaza el aparcado; 4096 lo
  escribe y el proceso llega a ~60,3–60,7 GiB sobre 62 GiB → watchdog del motor).
  La cota es la RAM del sistema, no la ruta del journal. Detalle y evidencia cruda:
  §15 de `WIRING-DESIGN.md` y sección «Cierre de fase 9» de `RESULT.md` (espacio del
  ejercicio, fuera de este repo); `docs/INTEGRATION-EXERCISE.md` (+ `.en`)
  actualizados.
