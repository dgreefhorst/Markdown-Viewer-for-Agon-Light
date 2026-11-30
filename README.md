# mdview — Markdown viewer voor de Agon Light

Een terminal-markdownviewer voor de Agon Light (en Agon Light 2 / Console8), gebouwd met de
[agondev](https://github.com/AgonPlatform/agondev)-toolchain (eZ80-clang).

Je leest `.md`-bestanden van de SD-kaart en scrollt er met de pijltjestoetsen doorheen.
Opmaak wordt omgezet naar kleur en structuur die het VDP-tekstscherm aankan.

## Wat het doet

| Markdown | Weergave op de Agon |
|---|---|
| `# t/m ######` koppen | kleur per niveau (geel, cyaan, groen, magenta, wit) |
| `**vet**`, `*cursief*` | vet wordt helderwit, cursief cyaan |
| `` `code` `` | groen |
| codeblokken (``` / ~~~) | groen, ingesprongen |
| `[tekst](url)` | blauw (linktekst, url weggelaten) |
| `![alt](img)` | magenta |
| lijsten `-`, `*`, `+`, `1.` | gele bullets/nummers, ingesprongen |
| `>` quotes | cyaan, ingesprongen |
| `---` / `***` | horizontale lijn over de breedte |
| tabellen | als platte regels |

Het woord-wrapt automatisch op de schermbreedte (80 kolommen op MOS, breder in de emulator).

### Tekenset

Het standaard Agon-font is Latin-1. UTF-8-bestanden worden bij inlezen geconverteerd, dus
Nederlandse en Europese accenten (`é ë ï ö ü ß à ç ñ °`), en typografische tekens
(`– — " " ' ' • …`) worden correct weergegeven.

## Bediening

| Toets | Actie |
|---|---|
| ↑ / ↓ | één regel scrollen |
| Page Up / Page Down | één pagina scrollen |
| Home / End | naar boven / onder |
| spatie | pagina omlaag |
| **F1** | volgende schermmode (meer/minder tekst op het scherm) |
| **F2** / Shift+F1 | vorige schermmode |
| `m` | volgende schermmode |
| `q` of Esc | stoppen |

De titel staat in de bovenbalk; de positie (`1-21/21`) en de actieve mode (`F1 mode:3`)
in de statusbalk.

## Schermmodi

Met F1 wisselt de viewer door een reeks tekstmodi. Bij elke wissel wordt de tekst opnieuw
gewrapt op de nieuwe breedte en wordt de viewport opnieuw opgebouwd.

| Mode | Grid | Kleuren | Geschikt voor |
|---|---|---|---|
| 0 | 80×60 | 16 | veel tekst, volledige kleuren |
| 3 | 80×30 | 64 | veel tekst, meeste kleuren (start) |

De emulator start standaard in een andere mode dan de Agon zelf; de viewer detecteert de
actieve mode en begint met de juiste instelling.

## Bouwen

Vereist de agondev-toolchain en dat `agondev-config` in je `PATH` staat (standaard staat
`$HOME/agondev/bin` in je `PATH`):

```sh
make            # -> bin/mdview.bin
make clean
```

Opties voor de emulator (zet `FAE_HOME` naar de emulatormap):

```sh
make emu        # kopieert mdview.bin naar sdcard/bin en start de emulator
```

Standaard linkt het op `0x040000` met 512 KiB RAM; dat past ruim (de buffers gebruiken ~250 KiB bss).

## Installeren en gebruiken

Kopieer `bin/mdview.bin` naar de SD-kaart, bijvoorbeeld in `/bin` of `/mos` (dan is het
een MOS-commando). Start daarna vanaf de MOS-prompt:

```
mdview /pad/naar/bestand.md
```

Zonder argument toont het de gebruiksaanwijzing.

## Beperkingen

- Alleen tekst op het tekstscherm; afbeeldingen worden niet geladen.
- Geen horizontaal scrollen; lange regels worden gewrapt op de schermbreedte.
- Bestanden tot ~100 KiB; grotere worden afgekapt (de app blijft werken).

## Projectstructuur

```
Makefile          bouwt met $(agondev-config --makefile)
src/main.c        scherm, statusbalk, toetsafhandeling, bestand inlezen
src/markdown.c    markdown-parser: regels, opmaak-runs, word-wrap, UTF-8 -> Latin-1
src/markdown.h    types en constanten
```
