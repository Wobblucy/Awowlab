# Spell Icon Table Generator

Which icon each spell has, for the app's spell icons.

```bash
python tools/spell-icon-generator/generate_spell_icon_table.py "<exports>" --listfile <community-listfile.csv>
#    -> tools/spell-icon-generator/output/spell_icon_table.csv
python tools/spell-icon-generator/generate_spell_icon_binary.py
#    -> AwowLab/data/spell_icon_table.bin
```

The exports are `spellmisc` and `manifestinterfacedata`, read from the game install as
[docs/UPDATE-FLOW.md](../../docs/UPDATE-FLOW.md), step 1, says. The listfile names the icons
the manifest leaves out.

`compress_icons.py` makes the icon images smaller; step 4 there has the whole way from the
game to the shipped icon pack.
