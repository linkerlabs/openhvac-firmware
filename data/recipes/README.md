# HVAC connection recipes

A recipe is a model-specific, additive override of a brand firmware's compiled UART profile
(for example, some units need inverted RX/TX lines). Files live in
`data/recipes/<brand>/<RECIPE_ID>.yaml`, where `<brand>` must match an existing
`yaml/brands/<brand>.yaml`. They are validated at build time and published to Home Assistant in
`channels.json` (`brands.<brand>.recipes`, next to the brand's compiled `uart` base).
Spec: `ha-linkerlabs/docs/hvac-recipes.md`.

```yaml
# data/recipes/<brand>/EXAMPLE-ID.yaml
id: EXAMPLE-ID          # optional, defaults to the file name
name: Example unit      # optional, defaults to id
models:                 # required, non-empty; '*' and '?' wildcards allowed
  - EXAMPLE-MODEL-1*
uart:                   # required; only the fields that differ from the brand
  inv_rx: true
  inv_tx: true
  # baud: 19200         # 1200 2400 4800 9600 19200 38400 57600 115200
  # parity: even        # none | even | odd
  # stop_bits: 2        # 1 | 2
verified: false         # optional (default false); true = tested on real hardware
notes: One line shown under the name   # optional
```

Validation rules (any violation fails `build.py` composition, `--test` and channel generation,
naming the file and field):

- `id`: 1-19 chars, `[A-Za-z0-9][A-Za-z0-9._+-]*`, unique per brand.
- `uart`: at least one key; only `baud`, `parity`, `stop_bits`, `inv_rx`, `inv_tx` (`poll_ms` is not allowed).
- `models`: non-empty list of non-empty strings (quote values that look like numbers).
- `verified`: optional boolean, default false. Unknown top-level fields are errors. `notes` is a single line.
- The folder name must be an existing brand.
