# Ejercicio de integración: kv-journal en un Strata limpio (26–27 dic 2026)

Objetivo: demostrar que el paquete publicado se consume como **dependencia externa**
desde un árbol de Strata limpio, sin tocar el código de la biblioteca y sin copiar
nada de los desarrollos originales. El plan completo y los logs del ejercicio viven
fuera del repositorio (`~/kv-journal-strata-integration/`); este documento es su
resumen auditables con los punteros de siempre.

- Ancla: tag `v0.2.36` de Niko1221/Strata (commit `498e8344`), que NO tiene ninguna
  capa de persistencia KV en disco: el ejercicio la **añade**, por eso no hay
  «mecanismo anterior» que comparar y las dos bases honestas son el recálculo y la
  imagen entera vía ficheros de sesión.
- Todo lo escrito queda fuera de `origin`: cero cambios en fuentes del engine.

## Resultado por fases (1–8 en verde; 9 cerrada en verde)

| Fase | Qué demuestra | Prueba |
|---|---|---|
| Entorno | clon limpio en el SHA del ancla | sonda `git rev-parse` |
| Install | `v0.1.3` instalado en un prefijo y encontrado con `find_package` | consumidor externo `EXTERNAL-OK` a la primera |
| Adaptador | conversión campo a campo `ConversationKv`→`KvLayer`, regla de includes mecánica en verde | `libkvj_adapter.a`; **0 acoplamientos de API** |
| Flujo | store → append×2 → close → reopen → discover → read → merge → bytes con tipos del engine | `KVJ-FLOW-OK tokens=16 chain=3+3 stages=2 bytes verified` |
| Recuperación | los cinco puntos de k1: cadenas tras reinicio, identidad, compatibilidad, corrupción, terminación abrupta | 5/5 (`P5-ALL-OK`) |
| Medidas | cadena incremental vs imagen entera por turno | tabla siguiente |
| Portabilidad | repetir adaptador+flujo con `v0.2.44` | bloque `ConversationKv` idéntico entre anclas; adaptador sin cambios; `KVJ-FLOW-OK` |
| Cableado+smoke | el módulo de cableado (`STRATA_KVJ_WIRING=ON`, opcional) engancha el paquete en la ruta real del ancla (open/save/load) y el binario HIP funciona entre procesos | run1 `parked 82 tokens in 73.8 ms` y journal escribe 119.350.312 B; run2 en proceso nuevo `restored 82 tokens from the journal` y prompt `84 = 82 reused + 2 read`; test `kvj_wire_test` `WIRE-OK` |
| Vida real (cerrada) | el ancla+cableada sirve como producción real; el ciclo aparcado→disco→reinicio→restaurado ocurre con el uso normal, y una entrada de 79.388 tokens se restauró tras reinicio de proceso y tras crash del motor; el A/B controlado quedó cerrado en verde a 79.818 tokens con la versión actual (números abajo, §15 del espacio del ejercicio) | números abajo (§13 y §15 del espacio del ejercicio); el cuelgue al aparcar ~150k quedó atribuido a la RAM del sistema |

## Medidas (ventana limpia; geometría sintética como `measurements/2026-12-26-chain-restore.txt`; persistencia ≠ inferencia, sin modelo)

Forma: prompt de 2048 tokens + 7 turnos de decode de 128 (total 2944), dos etapas.
Estas cifras comparan rutas entre sí; los tamaños absolutos reales los da la tabla
de la fase 9 (≈33,8 KB/token con KV int8 en esa máquina).

| ruta | escritura por turno | disco estable | restauración (mediana 7 reps) |
|---|---|---|---|
| cadena journal | 39,2 ms la base + ~0,8 ms cada delta (~2,1 MB) | 65.231.056 B | 35,3 ms (8+8 segmentos) |
| imagen entera | 31–40 ms cada turno (~50 MB) | 65.107.112 B | 9,8 ms (1+1 segmentos) |

- Ganancia: ~24× menos bytes escritos por turno y ~40× más rápida; y `best()` sirve
  cualquier prefijo intermedio, no solo el último turno guardado.
- Coste: restaurar la cadena es ~3,6× más lento que leer una imagen única (crece con
  los segmentos, como documenta la curva de coste de la propia biblioteca).
- El disco estable coincide porque la librería sustituye las entradas precedidas en
  cada `store()`; la métrica que distingue las rutas es la escritura por turno.

## Vida real (fase 9, cerrada en verde; ancla+cableada sirviendo como producción con el modelo real)

Montaje: el binario del ancla con `STRATA_KVJ_WIRING=ON` sirve en la máquina real
(mismo puerto y flags que la producción normal, un brazo a la vez), con el almacén
del paquete en un directorio propio y presupuesto de 4096 MiB. El uso normal de una
asistente real provee las conversaciones. No es ventana limpia: los tiempos conviven
con la inferencia del propio uso; los valores del motor son suyos, no de la
biblioteca aislada.

| Hecho (cita del log del engine) | Valor |
|---|---|
| Prefill de control, 120.031 tokens reales con el modelo cargado | 39 s |
| Aparcado al ser desalojada una conversación de 38.330 tokens: `parked 38330 tokens in 1057.8 ms` | `snapshot_bytes=1294237520` (1,29 GB escritos en 1,06 s; ≈33,8 KB/token con KV cuantizado a int8 en esta máquina) |
| En disco (formato del paquete, entrada v1 completa) | `namespaces/<ns>/persistent/1/stage-0.bin` 1.294.232.816 B + `index.bin` 305.248 B |
| Arranque de un proceso nuevo, mismo directorio: `restored 38330 tokens from the journal in 0.0 ms` | cargado a la caché del motor `(live) in 39,3–43,0 ms` (585 MB desde página cache); repetido en 3 arranques |
| Primera petición tras el reinicio: `prompt 59613 tokens = 59588 reused + 25 read` | la conversación continúa sin repagar el prefijo |
| Fallo encontrado y cerrado | aparcar una conversación de ~150k tokens no terminó en 94 s y el motor se autoabortó; atribuido a la RAM del sistema (60,3–60,7 GiB residentes sobre 62 GiB), no a la ruta del journal: con `conversation-cache-mib 3072` y huella recortada el ciclo completo funciona a 79.818 tokens (ver §15 del espacio del ejercicio) |

Nota verificada en el fuente del motor: el aparcado ocurre al desalojar (petición
nueva que sustituye a la conversación o desalojo por tope), no al parar el servidor.

Cierre del A/B controlado (27-12 tarde, ventana limpia con el paquete `332591c`
instalado y el binario re-enlazado con el wiring; prompt fijo de 292.867 chars):
`parked 79818 tokens in 13041.3 ms; bytes=1809908384` (≈22,7 KB/token) → proceso
nuevo: `restored 79818 tokens from the journal in 0.0 ms` y `(live) in 72,5 ms` →
siguiente request: `prompt 79839 tokens = 79818 reused + 21 read in 2751 ms`. Las
dos sondas que atribuyen el cuelgue de ~150k: con presupuesto 2048 MiB el motor
rechaza el aparcado (`skip parking: snapshot 2537 MiB exceeds available budget`) y no
hay crash; con 4096 MiB el aparcado se escribe (`parked 120031 tokens in 41147.0 ms;
bytes=2660882016`) pero el proceso llega a ~60,3–60,7 GiB residentes en una máquina
de 62 GiB y el watchdog del motor lo aborta. La cota es la RAM del sistema; la ruta
del journal no es el cuello.
La restauración en arranque nuevo es lo que convierte el journal en persistencia
usable entre reinicios.

### Día 2: la entrada grande, restaurada entre procesos y ante crash

Con presupuesto subido a 8192 MiB: aparcado de una conversación real de 79.388
tokens (`parked 79388 tokens in 3928.7 ms`, 2,04 GB en el almacén del paquete) y,
tras reinicio del proceso, `restored 79388 tokens from the journal in 0.1 ms` más
carga a la caché del motor en 90 ms (1,21 GB desde page cache, ≈13 GB/s); la
petición siguiente pagó solo el sufijo nuevo: `prompt 86526 tokens = 79388 reused +
7138 read in 5131 ms`, ~21 s ahorrados frente al prefijo completo. El mismo
mecanismo salvó una petición tras un autoaborto del motor (watchdog) a 88k:
`restored 78793 … (checkpoint) in 75.3 ms` y el reintento pagó solo 9687 tokens en
5,8 s. Dos límites importantes, ambos comprobados en el fuente del paquete:

- **El motor restaura primero desde su RAM aparcada**: con el proceso vivo, el
  journal no interviene (sin una sola línea suya en el log) y el coste es el mismo
  que recalcular. Su valor aparece solo donde la RAM se pierde: reinicio o crash.
- **El reuso de prefijos existe, pero con UNA sola frontera por entrada** (corregido
  27-12 con sonda; lo de «todo-o-nada» no era el mecanismo): `conversation_prefix`
  (`src/internal/core/conversation_cache.hpp:434`) compara los ids de **cada checkpoint
  guardado** contra los primeros `n` tokens de la consulta, y `best()`
  (`src/internal/core/conversation_disk.hpp:125-141`) recorre el estado vivo **y** los
  checkpoints de la entrada eligiendo la coincidencia más larga. O sea: el match es
  parcial y cruza conversaciones distintas — con la condición de que la entrada guarde
  una frontera ahí. Y solo guarda una: `session_checkpoints_to_save`
  (`src/conversation_file.cpp:1247`) conserva el checkpoint más profundo (o el más
  profundo «pinned») y `store()` (`src/internal/core/conversation_disk.hpp:233`)
  emplaza ese único. Por eso el reuso entre sesiones nuevas es escaso en la práctica.
  Sonda directa (`/tmp/opencode/kvj-prefix-probe.cpp`, 27-12): entrada de 24 tokens con
  checkpoints en 8 y 16 → consulta que comparte 16 y luego diverge = `tokens=16` (sí hay
  reuso entre conversaciones distintas); consulta que comparte 8 = 0 (en disco solo quedó
  la frontera 16); comparte 12 = 0 (no hay frontera en 12); consulta de longitud igual al
  prefijo vivo = match contra la frontera 16 (el estado vivo exige consulta estrictamente
  más larga). Lo pendiente son las **fronteras guardadas**, no el matcher: ver
  `docs/PREFIX-REUSE.md`.

El tamaño por token no es constante: 25,7 KB/token en la entrada de 79.388 frente a
33,8 en la de 38.330 (misma máquina, misma cuantización). La cota honesta para
dimensionar presupuestos es un rango (26–34 KB/token aquí), no un número único.
Aclaración del revisor (27-12), correcta: esa cifra es el **KV en frío escrito en
disco** (payload), no el consumo total del proceso: a 150k tokens son 3,9–5,1 GB de
KV, y el pico del proceso añade encima las copias temporales, los buffers de
transferencia, los índices y la memoria del motor. La política de tamaño debe
dimensionarse por ese pico medido (en esta máquina, ~60,5 GiB residentes con el
motor cargado), no por la cifra del payload. El
cuelgue al aparcar ~150k quedó atribuido por diferencia: un bench en ventana limpia
de la librería sola (`tools/store_big_cost.cpp`, crudo en
`docs/measurements/2026-12-27-store-large-image.txt`) muestra `store()` plano a
~1,48 GB/s de 1,3 a 5,1 GB (medianas de 3 pasadas, varianza <1,5 %): 5,06 GB en
3,4 s. Los aparcados reales del motor con entradas del mismo tamaño se degradaron de
1,2 a 0,11 GB/s (1,06→3,9→10,9→21,2 s), coincidiendo con las firmas observadas de
RAM agotada. Conclusión [inferencia por diferencia; el bench dispuso de 60 GiB libres
donde el motor tenía ~0,1]: el colapso es del lado motor/memoria del sistema, no de
la librería; y el guard de presupuesto del paquete siempre rechazó en seco, nunca
reintentó en bucle.

## Hallazgos para v0.2

1. **Colisión de nombres publicada**: los encabezados instalados `strata/core/*`
   comparten rutas y nombres con los del engine pero tienen layouts divergentes
   (el campo `row_base` existe en el paquete y no en las anclas). Mezclar ambas
   copias en un binario compila y linkea limpio y corrompe en silencio. Hasta que
   el namespace interno se renombre (objetivo B), la regla es una sola copia de
   esos encabezados por TU de compilación.
2. **Contrato de corrupción**: `best()` puede ofrecer una cadena corrupta por diseño
   («payloads validated on reuse»); la puerta fail-closed está en `read_snapshot`.
   Un integrador que valide solo `best()` verá fail-open donde no lo hay.
3. **Política de deltas**: los append se rechazan cuando los deltas de una entrada
   superan la mitad de sus bytes base; el cableado de Strata debe elegir tamaños de
   delta con esa política, y las estimaciones de reserva deben cubrir lo serializado
   de verdad.
4. **Cerrado (27-12) — `Entry.chain` vacía en entradas v1**: `find()` solo exponía
    `chain` para entradas journal (con appends); una entrada escrita solo con
    `store()` devolvía `chain` vacía y sus ficheros por stage quedaban solo en
    `files` (no expuesto). En el uso real la ruta dominante de escritura ES la imagen
    completa (el primer bloque aparcado por un motor al desalojar es un `store()`
    entero): el cableado del ejercicio tropezó aquí en su primera entrada de tamaño
    real — tuvo que sondear `segment_path(serial, stage, 0)` y leer un segmento por
    stage. **Resuelto en `main`**: la API pública `read_chain`/`merged_chain`
    (`src/kv_journal.cpp:418`, `:449`) trata de forma uniforme entradas v1 y v2
    (`chain` vacía ⇒ un stage con su segmento, `src/kv_journal.cpp:426-428`), con
    test `kv_journal_chain_api_test`; el cableado del ejercicio la usa y su prueba
    `WHOLE-OK v1 entry (empty chain) loads from its stage files` la cubre. El revisor
    externo retiró este hallazgo (27-12).
 4b. **ABIERTO — pocas fronteras de checkpoint guardadas por entrada** (problema
    DISTINTO del anterior, y con un mecanismo distinto del que escribí aquí por la
    mañana): el matcher sí hace coincidencia parcial de prefijo y sí cruza
    conversaciones distintas, pero la entrada guarda **un solo** checkpoint
    (`conversation_file.cpp:1247` + `conversation_disk.hpp:233`), así que solo existe
    una frontera donde reutilizar. Y la frontera que importa se descarta: el motor marca su
    prefijo compartido (raíz del system prompt, o `pin=N`) y la ruta de ficheros de sesión
    la prefiere al persistir (`conversation_file.cpp:1247-1262`), pero la ruta del journal
    elige el más profundo ignorando el pin (`conversation_disk.hpp:542-546`); sondeado con
    una raíz `pinned` de 16 + un periódico de 38, en disco queda 38 y un chat nuevo que
    comparte 16 hace `tokens=0`. Sonda y diseño en `docs/PREFIX-REUSE.md`: P1-a respetar el
    pin (sin cambio de formato) y P1-b guardar hasta `k` fronteras como longitudes (los ids
    de esas fronteras son prefijos de `live.ids`, que el índice ya guarda: coste
    `O(#fronteras)`, no `O(#fronteras × longitud)`). **P1 MEDIDO EN EL MOTOR 27-12**
    (brazo `latest` con `v0.3.0`): dos conversaciones distintas que comparten un system
    prompt de ~120k tokens — la nueva arranca en la frontera compartida (`restored 120024
    tokens from the journal`, la longitud del prefijo, no los 120067 de la conversación
    aparcada) y su primer token baja de 34,6 s a 6,3 s. Hace falta que el consumidor pida
    la frontera: en Strata es `"strata_prefix"` en la petición, que el serve traduce a
    `pin=N` y el motor a `pinned` (`docs/PREFIX-REUSE.md` §4quater); sin esa clave el
    mismo experimento da `0 reused`.
5. **Cota de tamaño por entrada**: la escala real de un bloque medida en la fase 9
   es un RANGO, no un número: 25,7–33,8 KB/token con la caché KV cuantizada a int8
   de esa máquina (38.330 tokens → 1,29 GB; 79.388 tokens → 2,04 GB). El integrador
   debe dimensionar su presupuesto a partir de ese rango para SU cuantización y su
   contexto esperado; el guard de la librería protege el disco, no al consumidor de
   un bloque más grande que su presupuesto. En la fase 9, el motor del ancla se colgó
   dos veces intentando aparcar ~150k tokens bajo presupuesto 4096 MiB y se autoabortó
   por su watchdog; **atribución cerrada 27-12 tarde** con dos sondas: con
   presupuesto 2048 MiB el motor rechaza el aparcado (`skip parking: snapshot 2537 MiB
   exceeds available budget`) sin crash, y con 4096 MiB el aparcado se escribe
   (`parked 120031 tokens in 41147.0 ms`) pero el proceso llega a ~60,3–60,7 GiB
   residentes sobre 62 GiB de la máquina y el watchdog lo aborta — la cota es la RAM
   del sistema, no la ruta del journal (que restauró 79.818 tokens en 0,0 ms con el
   ciclo cerrado en verde). Una política de longitud máxima de conversación
   journalizada sigue siendo la mitigación práctica para máquinas con poca RAM. Esto
   se une al hallazgo 3: la política de tamaño de delta y la de entrada completa
   comparten la misma cota.

6. **La sesión real de un agente confirma la cota y añade un fallo del motor
   ajeno al journal**: con el brazo `latest` (`v0.3.0`) como servidor de una sesión de
   OpenCode, la conversación llegó a 171.301 tokens y el reuso dentro del proceso
   funcionaba (`168211 reused + 17 read in 466 ms`), pero **no llegó a escribirse ningún
   `parked`** de esa entrada. Al pedir la siguiente petición (477 y después 501 tokens) el
   motor se quedó sin CPU ni disco durante 180 s y el serve lo cerró dos veces con la
   firma del issue propio del motor (`the engine and the server lost step`, #481), sin
   procesar la petición: en `ab/engine-latest.log` no hay ninguna línea de ese prompt. El
   contexto medido en ese momento: `free -g` con ~0-3 GiB disponibles, `vmstat` en página
   intenso (`si/so` de ~10^5 bloques/s), `checkpoint pool: took 7 checkpoints ready …
   allocated 3 fresh` y `KV streaming: … OVERFLOW (too few resident cells)` con el tope de
   la caché de conversaciones subido a 8192 MiB. [Inferencia] el disparador es retener
   dos conversaciones de ~170k (≈5 GB cada una por el rango del hallazgo 5) más el modelo
   en 62 GiB; el journal no interviene — restauró correctamente en las ejecuciones de 120k.
   Para esta máquina: mantener el tope en 3072-4096 MiB y hacer la prueba de sesión real
   por debajo de ~120k tokens; 170k queda para una máquina con más RAM.
   La hipótesis de que el `OVERFLOW` de celdas residentes era el disparador se probó
   (27-12, ejecución controlada con `--kv-resident 16384`, ventana limpia 17:37): la carga de
   153.829 tokens entró en frío (`153829 = 0 reused + 153829 read in 44462 ms`, 45,3 s al
   primer token) y el aparcado no llegó a completarse: el motor se colgó en esa misma fase
   (`request: parking the previous conversation -1` durante 136 s, con `memory: 61474 MiB
   resident, 2571 MiB in swap, 337 MiB RAM available; 13111 major page faults` y `GPU work
   paused by the graphics driver: … 38081 ms in this request`). El watchdog paró el motor
   (`issue #29`) y la petición murió con `HTTP 503 … the engine stopped unexpectedly
   (killed by signal 6 (SIGABRT, Aborted)): memory: 61334 MiB resident, 2791 MiB in swap,
   409 MiB RAM available`. Tras el reinicio, la segunda lectura volvió a entrar en frío
   (`153850 = 0 reused + 153850 read in 44846 ms`). [Inferencia] subir `--kv-resident`
   empeora el caso (fija más memoria anfitriona junto al modelo); la cota sigue siendo la
   RAM del sistema. El brazo quedó revertido a `8192`.

## Invasividad

Sobre el árbol limpio: un módulo CMake propio (opción `OFF` por defecto), una línea
de `include()` en su `CMakeLists.txt`, y los ficheros del ejercicio (adaptador,
tests de flujo/recuperación, herramienta de medida) fuera del árbol. Cero cambios
en fuentes del engine.

## Re-auditoría

El binario `kvj_flow_test` y las herramientas `kvj_recovery_test`/`kvj_measure` se
reconstruyen desde el prefijo instalado del paquete (`find_package` o `-Iprefix/include`
enlazando `libkv_journal.a`); las medidas deben repetirse en ventana limpia. Los
logs completos (configure, builds, matrices, crudo de medidas) están en el espacio
del ejercicio.

El cableado y la vida real (fases 8–9) se re-auditan desde el espacio del
ejercicio: construir el binario del ancla con `STRATA_KVJ_WIRING=ON` (rama local
`local/kvjournal-exercise`, commits `afe1304` + `c0516ba`, nunca se empuja a un
remoto ajeno); lanzar `ab/run-strata-kvj-ab.sh`; comprobar en el log del engine
`grep -nE "kv-journal wiring|parked |restored |stall report"`. La evidencia de disco
de la fase 9 (entradas de 1,29/2,04/1,19 GB) se conserva a propósito en el
directorio del ejercicio. Las comprobaciones del día 2 sobre el fuente del paquete:
`conversation_prefix` (semántica de match) en `include/strata/core/conversation_cache.hpp`
(ruta de entonces; hoy `src/internal/core/conversation_cache.hpp`);
descartes de apertura en `conversation_disk.hpp` y `conversation_disk_index.hpp`.
