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

## Resultado por fases (1–8 en verde; 9 en curso)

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
| Vida real (en curso) | el ancla+cableada sirve como producción real y el ciclo aparcado→disco→reinicio→restaurado ocurre con el uso normal | números abajo; un cuelgue sin atribuir al aparcar ~150k tokens |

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

## Vida real (fase 9, en curso; ancla+cableada sirviendo como producción con el modelo real)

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
| Fallo encontrado | aparcar una conversación de ~150k tokens no terminó en 94 s y el motor se autoabortó; causa en estudio (ver hallazgo 5) |

Nota verificada en el fuente del motor: el aparcado ocurre al desalojar (petición
nueva que sustituye a la conversación o desalojo por tope), no al parar el servidor.
La restauración en arranque nuevo es lo que convierte el journal en persistencia
usable entre reinicios.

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
4. **`Entry.chain` vacía en entradas v1**: `find()` solo expone `chain` para entradas
   journal (con appends); una entrada escrita solo con `store()` devuelve `chain`
   vacía y sus ficheros por stage quedan solo en `files` (no expuesto). En el uso
   real la ruta dominante de escritura ES la imagen completa (el primer bloque
   aparcado por un motor al desalojar es un `store()` entero): el cableado del
   ejercicio tropezó aquí en su primera entrada de tamaño real — tuvo que sondear
   `segment_path(serial, stage, 0)` y leer un segmento por stage. Para v0.2 esto es
   primario, no un caso límite: o `find()` rellena `chain` con un segmento por
   stage, o se expone `stages()`.
5. **Cota de tamaño por entrada**: la escala real de un bloque medida en la fase 9
   fue ≈33,8 KB/token con la caché KV cuantizada a int8 de esa máquina
   (38.330 tokens → 1,29 GB). El integrador debe dimensionar su presupuesto a
   partir de esa tasa para SU cuantización y su contexto esperado; el guard de la
   librería protege el disco, no al consumidor de un bloque más grande que su
   presupuesto. En la fase 9, el motor del ancla se colgó intentando aparcar ~150k
   tokens (~5 GB > su presupuesto, 1,2 GB de VRAM libres) y se autoabortó por su
   watchdog; la causa exacta (cableado vs. motor) está en curso de atribución, y
   una política de longitud máxima de conversación journalizada es la mitigación
   honesta mientras tanto. Esto se une al hallazgo 3: la política de tamaño de
   delta y la de entrada completa comparten la misma cota.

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
`grep "kv-journal wiring\|parked \|restored \|stall report"`. La evidencia de disco
de la fase 9 (`stage-0.bin` de 1,29 GB) se conserva a propósito en el directorio
del ejercicio.
