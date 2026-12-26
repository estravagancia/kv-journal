# Benchmark reproducible — coste de restauración de la cadena

Qué mide: leer cada fichero de segmento con `read_snapshot` y unirlos con
`merge_segments` (API pública), frente a leer una única imagen entera con los
mismos tokens finales. Solo CPU, datos sembrados, sin modelo ni motor.

## Comando

```sh
tools/run-bench.sh            # usa build/ y escribe docs/measurements/<fecha>-chain-restore.txt
```

El script:
- comprueba con `pgrep` que no hay motor residente (`strata serve`, `generate`,
  `llama-server`, `vllm`, `sglang`); si lo hay, se niega a medir. No mata nada.
- compila `kv_journal_chain_cost` en Release.
- guarda en la salida fecha, host, compilador, memoria disponible, método,
  caveat y la tabla cruda.

Protocolo recomendado para citar números: ventana limpia (skill `ventana-limpia`
del entorno), una ejecución; la sonda ya hace 7 repeticiones por fila y reporta
mediana/mín/máx. El escenario es fijo: geometría 3, una capa K/V, 8192 B por
celda, `live.ple` de 4 MiB en la base; 4 tokens por segmento; la cadena llega a
32 ficheros (límite real: base + 31 deltas).

## Crudo vigente

`docs/measurements/2026-12-26-chain-restore.txt` (producción parada por el
usuario, 26-12-2026):

| ficheros | tokens | mediana ms | mín | máx |
|---------:|-------:|-----------:|----:|----:|
| 1 | 4 | 1,128 | 1,115 | 2,626 |
| 2 | 8 | 1,092 | 1,085 | 1,097 |
| 9 | 36 | 1,203 | 1,195 | 1,221 |
| 17 | 68 | 1,347 | 1,317 | 1,358 |
| 32 | 128 | 1,606 | 1,586 | 1,715 |
| 1 (imagen entera) | 128 | 1,278 | 1,258 | 1,677 |

## Límites de la medición

- La API pública copia los buffers K/V a `std::vector` al leer; el motor de
  Strata usa lectores respaldados por fichero. Estos números valen para la
  biblioteca, no como tiempo de restauración del motor.
- No es un benchmark end-to-end de inferencia (TTFT/throughput): no se ha
  medido con modelo ni GPU.
- Es un único equipo (Ryzen 7 9800X3D, disco local); no hay portabilidad
  afirmada.
