# Identidad recomendada para el consumidor

La biblioteca no deriva la identidad: el consumidor aporta `Identity`
(`model`, `config`) y `Options::compatibility`. Esta especificación fija qué
debe cubrir esa identidad para que dos entradas restauradas sean
intercambiables.

## Campos recomendados

1. **Modelo y pesos**: identificador del modelo y hash de los pesos cargados
   (no solo el nombre del fichero: dos descargas del mismo nombre pueden
   diferir).
2. **Tokenizador**: versión/hash del tokenizador; un cambio de tokenización
   invalida el prefijo aunque el texto sea el mismo.
3. **Cuantización y geometría KV**: esquema de cuantización, número de
   capas, `heads`, `head_dim`, `page_size` e `idx_dim`; la geometría
   determina el tamaño de celda y por tanto la validez de los buffers.
4. **Formato del estado**: versión del formato de sesión (v1/v2, ver
   `docs/STRSESS-FORMAT.md`) y `cvec` (con/sin checkpoint de estado
   adicional).

## Regla

- La identidad debe ser **por contenido**: cualquier cambio en los campos
  anteriores produce una identidad distinta. La biblioteca la trata como
  opaca; un `compatibility` distinto se omite sin borrar la entrada
  (`docs/API.md`).
- No usar el argv, el exe, el entorno ni la GPU como identidad: eso es
  propiedad del motor, no de la entrada.
- Si un campo no está disponible, omitirlo es preferible a inventarlo:
  la entrada queda menos reutilizable, pero nunca incorrecta.
