# Open Grid preset format (open, plain XML)

You can read and write every Open Grid file with any text editor or XML library. Nothing is binary except optional base64 data blocks.

## Patch / global preset (`.sgpatch`)
```xml
<SpectraGridPatch version="1" name="My Bass">
  <Settings voices="8" mode="0" glide="0" bend="2" ... gridMode="0"/>
  <Node id="3" type="osc_saw" x="120" y="48" global="0" label="Osc 1" sparse="1" lock="0,4">
    <P n="Detune" v="0.12"/>              <!-- only values that differ from the default -->
    <Extra key="table" data="...base64 float32..."/>
    <ExtraS key="file" value="kick.wav"/>
  </Node>
  <Cable s="3" sp="0" d="7" dp="0"/>      <!-- source node/port -> destination node/port -->
  <MacroMap m="0" n="3" p="2" lo="0" hi="1"/>
  <CcMap cc="74" ch="0" n="3" p="2" lo="0" hi="1"/>
  <Panel ...>...</Panel>                  <!-- the product UI layout -->
</SpectraGridPatch>
```
- **`sparse="1"`** (v39): any parameter that isn't listed is at its default. Older files without it list every parameter, and they still load.
- **`v`** holds the value in the parameter's own units (Hz, ms, dB, ...). It's written as the shortest number that reads back to exactly the same 32-bit float.
- **`lock`** lists the parameter indices that are locked against presets and Random.
- **Extra data** (drawn waves, tables, samples) is base64 of little-endian float32 arrays. It's written only when the module has such data.

## Module preset (`.ogmod`)
```xml
<ModulePreset type="filter_svf" module="SVF Filter" sparse="1">
  <P n="Cutoff" v="880"/>
</ModulePreset>
```
- **Location:** `<presets>/<module type>/[<Category>/]<Name>.ogmod`. A subfolder is a category.

## Global preset locations
- **Path:** `<user presets>/<Category>/<Name>.sgpatch`. Files in the root are in the "User" category.
