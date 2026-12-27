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

## Resultado por fases (todas en verde)

| Fase | Qué demuestra | Prueba |
|---|---|---|
| Entorno | clon limpio en el SHA del ancla | sonda `git rev-parse` |
| Install | `v0.1.3` instalado en un prefijo y encontrado con `find_package` | consumidor externo `EXTERNAL-OK` a la primera |
| Adaptador | conversión campo a campo `ConversationKv`→`KvLayer`, regla de includes mecánica en verde | `libkvj_adapter.a`; **0 acoplamientos de API** |
| Flujo | store → append×2 → close → reopen → discover → read → merge → bytes con tipos del engine | `KVJ-FLOW-OK tokens=16 chain=3+3 stages=2 bytes verified` |
| Recuperación | los cinco puntos de k1: cadenas tras reinicio, identidad, compatibilidad, corrupción, terminación abrupta | 5/5 (`P5-ALL-OK`) |
| Medidas | cadena incremental vs imagen entera por turno | tabla siguiente |
| Portabilidad | repetir adaptador+flujo con `v0.2.44` | bloque `ConversationKv` idéntico entre anclas; adaptador sin cambios; `KVJ-FLOW-OK` |

## Medidas (ventana limpia; geometría sintética como `measurements/2026-12-26-chain-restore.txt`; persistencia ≠ inferencia, sin modelo)

Forma: prompt de 2048 tokens + 7 turnos de decode de 128 (total 2944), dos etapas.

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
