# SPARKADE für den PicoBoy Color Plus

19 Arcade-Spiele von [sparkade.de](https://sparkade.de) als **eine Firmware in C** für den
**PicoBoy Color Plus** (RP2350, Display 240×280, Joystick, Tasten A und B): dunkles Blau,
leuchtende Linien, schräge Kästen und drei Modi je Spiel (NORMAL, FAST, EXTREME).

![Die 19 Spiele](bilder/uebersicht.png)

| Spiel | Was es ist |
|---|---|
| **ZYKLO** | um den Kern kreisen und durch die Lücken einlaufender Sechsecke schlüpfen |
| **PLASMACUT** | am Rand laufen, Flächen abschneiden, 75 % erobern |
| **ORBITAX** | sich durch ein Labyrinth aus Ringen nach außen ziehen, bevor der Kern einen verschluckt |
| **VOLTHOP** | isometrisch vorwärts hüpfen, vor der Sturmwand her |
| **SLINGZ** | mit dem Blitz-Greifhaken durch eine Schlucht schwingen |
| **WARPRUSH** | durch einen 3D-Tunnel rasen, durch die Lücken der Tore |
| **ZAPBRICK** | Steine zerschlagen, mit Kettenblitzen |
| **BASTION Z** | den Kern in der Mitte rundum verteidigen |
| **NEONBITE** | Labyrinth leerräumen, Phantomen ausweichen |
| **SERPEX** | leuchtende Schlange |
| **SYNAPSE** | Folgen merken und wiederholen |
| **FLUXPAIR** | Paare finden, während die Ladung abläuft |
| **NEONDRIFT** | eine Kugel eine endlose 3D-Bahn hinablenken |
| **VECTORJET** | 3D-Rail-Shooter über einer Gitterlandschaft |
| **DRAINLINE** | Leitungsstücke drehen, bevor der Strom losläuft |
| **CONQUERX** | Zugspiel auf Sechsecken gegen den Computer |
| **APEXWIRE** | 3D-Rennen im Drahtgitter, drei Strecken als Cup |
| **CAVEX** | mit Schub und Schwerkraft durch Höhlen zum Ausgang fliegen |
| **SKYHOP** | von Deck zu Deck immer höher hüpfen |

## Aufspielen

`dist/sparkade.uf2` auf das Laufwerk kopieren, das der PBC+ im Boot-Modus zeigt. Läuft SPARKADE
schon, geht es ohne BOOT-Taste: Die Firmware meldet sich am USB als serielles Gerät „PBC+ SPARKADE“
und startet als Boot-Laufwerk neu, sobald man den Port mit 1200 Baud öffnet (so schaltet
[PBC+ Autoflash](https://github.com/hcl1981/pbc-autoflash) auch Arduino-Sketche um). Zum Ausprobieren
am PC: `pbconpc dist/sparkade.uf2` ([PBConPC](https://github.com/hcl1981/PBConPC)).

## Bedienung

- **Menü:** links/rechts wählt das Spiel, hoch/runter oder A den Modus, B startet. Die Belegung
  jedes Spiels steht auf seiner Karte.
- **Im Spiel:** B ist die Haupttaste. A und B zusammen eine Sekunde halten führt zurück ins Menü.
- **Game Over:** B noch einmal, A ins Menü. Bestwerte je Spiel und Modus bleiben im Flash erhalten.

## Bauen

    ./build.sh            # ergibt dist/sparkade.uf2

Gebraucht werden `cmake`, `arm-none-eabi-gcc` und das Pico SDK (zeigt `PICO_SDK_PATH` auf eines,
wird es benutzt, sonst lädt CMake es).

Am PC ohne Gerät, mit Prüfung auf Speicherfehler:

    tools/host.sh                                   # baut build-host/host
    build-host/host 'g0,0; w120 sbild; p'           # Spiel 0, Modus 0, 120 Bilder, Bild speichern
    python3 tools/shot.py --corners --sheet blatt.png bild.ppm

## Aufbau

- `src/sp.h`: die ganze Schnittstelle zwischen Gerüst und Spielen (Zeichnen, Schrift, Ton, Eingabe).
- `src/sp_core.c`, `sp_gfx.c`, `sp_snd.c`: Startbild, Menü, Game Over, Bestwerte, Zeichenroutinen (Linien,
  Kreise und Scheiben mit geglätteten Kanten), Ton.
- `src/games/NAME.c`: je Spiel eine Datei. Wie man eines schreibt, steht in `PORTIEREN.md`.
- `src/pbc/`: Display, Tasten, Ton und Flash des PBC+.
- `original/`: die Browser-Fassungen von sparkade.de als Vorlage, mit Bildern.
- `tools/`: PC-Bau, Bildschirmfotos, Schrifterzeugung.

## Lizenz

Code und Spiele: MIT, siehe `LICENSE`. Die Schrift ist Lato (SIL Open Font License, `LICENSE.lato`).
