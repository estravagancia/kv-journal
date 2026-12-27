# Formato STRSESS v1/v2 (especificación independiente)

Fuente: `src/conversation_file.cpp` (`kMagic`, `kVersion`,
`kVersionJournal`, `header_bytes`, `put_payload`). Enteros little-endian;
solo plataformas little-endian y IEEE-754 (`static_assert` en el fuente).

## Cabecera (64 bytes)

| Offset | Tamaño | Campo |
|---|---|---|
| 0 | 8 | magia `STRSESS\x01` |
| 8 | 4 | `version` u32 (1 o 2) |
| 12 | 4 | `header_size` u32 (= 64) |
| 16 | 8 | `model` u64 (identidad) |
| 24 | 8 | `config` u64 (identidad) |
| 32 | 8 | `payload` u64 (bytes de payload) |
| 40 | 16 | reservado (cero) |
| 56 | 8 | `header_hash` u64: `session_hash64(bytes 0..55, seed 0)` |

## Payload

Secuencia de enteros de 8 bytes y vectores (`u64` de longitud seguida de
los elementos, `i64` para enteros con signo):

1. Geometría: `i64` por entrada de `geometry` (la longitud no está en el
   fichero: la fija el lector desde sus límites).
2. `i64 layer_lo`, `i64 layer_hi`, `u64 cvec` (0/1).
3. Checkpoint vivo (`put_checkpoint`): `vec ids`, `u64` de `imgs` + pares
   (`i64 start`, `u64 hash`), `vec gdn`, `vec ple`, `vec tails`,
   `vec dead`, `vec block_pos`, `u64 used`.
4. `u64` de número de checkpoints y cada uno como en 3.
5. `u64` de capas KV. Por capa: cabecera de 7 `i64`
   (`format, cells, heads, head_dim, page_size, pooled_rows, idx_dim`) y,
   solo en v2, `i64 row_base`. Luego 5 buffers (`u64` de longitud +
   bytes): `k`, `v`, `k_scale`, `v_scale`, `pooled`.
6. Si aplica, un trailer de 16 bytes con magia `LOOPKEY1`
   (`0x4c4f4f504b455931`) y `u64 loop_key`.

## Diferencia v1/v2

- v2 añade un `i64 row_base` por capa KV y solo se escribe cuando alguna
  capa tiene `row_base != 0` (una imagen completa es byte-idéntica a v1).
  Los lectores aceptan ambas versiones; en v1 `row_base` se toma como 0.

## Hash de cabecera

`session_hash64` (semilla 0) sobre 56 bytes: cuatro carriles inicializados
con la semilla y las constantes `P1..P5` del fuente; cada bloque de 32
bytes pasa por `round1`; el digest combina los carriles con rotaciones y
la longitud total. La implementación de referencia independiente está en
`tools/strsess_header_check.py` (solo cabecera y trailer de tamaño, sin
enlazar kv_journal): valida magia, versión, `header_size`, checksum y
que `payload + 64 + 16` no exceda el fichero.
