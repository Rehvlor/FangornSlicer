# Bambu Lab printers taken from BambuStudio

BambuStudio (bambulab/BambuStudio, AGPL-3.0) ships printers before this bundle has them. The H3C
and P3C, with their processes and filaments, come from it as Bambu writes them: BBL presets keep
Bambu's own `setting_id` and model codes, as for every BBL preset, while each filament takes Orca's
`filament_id` (`OF…`) from its product, never Bambu's catalog id (`GF…`), which
`resources/printers/bambu_filament_ids.json` translates where an id crosses to a Bambu printer.

Keys BambuStudio defines and this program does not are left out, so the printer's default
applies; `chamber_temperatures` is written under its current name, `chamber_temperature`.

## What the engine provides for them

Their start and filament change G-code read two values BambuStudio gives the placeholder parser:

- `fins_extrude_safe_temp`, a filament option: the hotend temperature at which the printer may
  extrude through the hotend's fins (`M650.11`), 0 to disable it. Bambu's profiles set it on their
  product bases; the imported presets carry the value their product resolves to in BambuStudio.
- `initial_no_support_nozzle_id`: the nozzle the first non-support filament starts on, by the rule
  of `initial_nozzle_id`.

## What is left out

The H3C's nozzle rack and the P3C have a nozzle for 2.85 mm TPU, the `TPU285` nozzle volume type.
This program has no such volume type and no per-nozzle filament diameter, so that extruder variant
is left out: the rack slot is listed as Standard, and the 2.85 mm TPU filaments, which only that
variant could print, are not shipped.
