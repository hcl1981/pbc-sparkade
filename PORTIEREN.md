# Ein Sparkade-Spiel auf den PicoBoy Color Plus bringen

SPARKADE (sparkade.de) ist Jans Sammlung von 21 Arcade-Spielen im Browser: dunkelblau,
leuchtende Linien, schräge Kästen, drei Modi (NORMAL blau, FAST rot, EXTREME violett).
Hier entsteht dieselbe Sammlung als **eine Firmware in C** für den PicoBoy Color Plus
(RP2350, 150 MHz, mit FPU; Display 240×280 hochkant; Joystick, Tasten A und B; Piezo).

Das Grundgerüst ist fertig: Startbild, Menü, Wahl des Modus, Game-Over-Bild, Bestwerte,
Zeichenroutinen, Schrift, Ton. **Ein Spiel ist genau eine Datei `src/games/NAME.c`**, die
ein `sp_game_t` füllt. Dort liegt jetzt ein Platzhalter; du ersetzt ihn durch das Spiel.

## Was du liest, bevor du anfängst

1. `src/sp.h` vollständig: das ist die ganze Schnittstelle, mit Erklärungen.
2. Den Platzhalter `src/games/NAME.c`: so ist ein Spiel eingehängt.
3. Das Original: `original/NAME.html` (eine Datei, JavaScript mit Canvas; das Spiel steht im
   `<script>`). Bilder davon: `original/bilder/NAME_1.png` (Startkarte), `_2.png`, `_3.png`
   (bei den neueren Spielen bis `_5.png`), aufgenommen in 360×420. Die Startseite der Sammlung: `original/bilder/00_start.png`.
4. Bei Bedarf `src/sp_gfx.c` (wie teuer ist was) und `src/sp_core.c` (was das Gerüst schon tut).

## Was „umsetzen“ heißt

- **Dasselbe Spiel:** Regeln, Punkte, Tempo, Schwierigkeitsstufen und Spielgefühl wie im
  Original. Lies die Konstanten aus dem JavaScript ab (Geschwindigkeiten, Zeiten, Punktwerte,
  was NORMAL/FAST/EXTREME unterscheidet) und rechne Längen auf das kleinere Bild um. Was im
  Original zufällig ist, bleibt zufällig (`sp_rnd`, `sp_rndf`).
- **Dieselbe Grafik:** die Formen, Farben und Effekte des Originals, mit den Mitteln von
  `sp.h` nachgezeichnet: `sp_backdrop`, `sp_glow_line`, `sp_glow_circle`, `sp_bolt`,
  Farben aus `sp_th` (Modus) und den festen Farben. Sieh dir die Bilder des Originals an und
  vergleiche deine Bildschirmfotos damit. Partikel, Blitze, Aufleuchten bei Treffern,
  Bildschirmwackeln: übernehmen, soweit die Rechenzeit reicht.
- **Auf 240×280 und zwei Tasten gebracht:** Das Original wird mit Maus, Wischen oder Tastatur
  bedient. Hier gibt es Joystick (4 Richtungen und Druck = `SP_C`), **B = Haupttaste** (starten,
  schießen, bestätigen), **A = Nebentaste**. Wähle die Belegung, die sich am Gerät am besten
  spielt, und schreibe sie in drei kurzen Zeilen in `.help` (je höchstens 30 Zeichen, Englisch).
  Wo das Original mit dem Finger frei zeigt (z. B. ein Feld antippen), nimm einen Cursor, den
  der Joystick bewegt (mit `in->repeat` für Raster), oder eine direkte Steuerung.
- **Kein eigenes Menü:** Startkarte, Wahl des Modus, Pause, Game-Over-Bild und Bestwerte macht
  das Gerüst. Dein Spiel beginnt sofort in `start(mode)` und meldet sein Ende, indem `update`
  `false` zurückgibt. Eine kurze Einblendung zu Beginn („WAVE 1“, „READY“) ist gut. Eine Pause
  gibt es nicht.
- **Texte englisch**, in Großbuchstaben wie im Original. Kommentare im Code englisch, knapp.

## Regeln für den Code

- **Nur deine Datei** `src/games/NAME.c` ändern. Nichts am Gerüst, an `games.c`, an anderen
  Spielen. Fehlt dir etwas im Gerüst, baue es in deiner Datei (als `static`) und nenne es in
  der Abgabe; findest du einen Fehler im Gerüst, nenne ihn, arbeite darum herum.
- Alles `static` außer `const sp_game_t game_NAME`. Keine Namen, die mit `sp_` beginnen.
- **Speicher:** statische Variablen des Spiels zusammen höchstens etwa 8 KB. Mehr (Karten,
  Partikelfelder, Tabellen) aus `sp_alloc()` in `start()`; es gibt 96 KB, die beim nächsten
  Spielstart wieder frei sind. Kein `malloc`.
- **Stapel:** nur 4 KB. Keine Felder über etwa 256 Bytes als lokale Variablen, keine tiefe
  Rekursion (Flutfüllen mit eigener Liste aus `sp_alloc`).
- **Zahlen:** `float`, nie `double` (der Chip rechnet nur `float` schnell; gebaut wird mit
  `-Wdouble-promotion -Werror`). Also `sqrtf`, `fabsf`, `atan2f`, `floorf` aus `<math.h>`,
  und `sp_sin`/`sp_cos` statt `sinf`/`cosf`. `printf` mit `%f` vermeiden: Zahlen mit
  `sp_fmt("%d.%02d", ...)` aus ganzen Zahlen setzen.
- **Rechenzeit:** Ein Bild soll in etwa 12 ms gezeichnet sein (das Gerät schafft dann 50 bis
  60 Bilder pro Sekunde). Faustwerte bei 150 MHz: `sp_backdrop` 1,5 ms; eine `sp_glow_line`
  über den halben Schirm 0,15 ms (fünf Linien); eine einfache `sp_line` 0,03 ms; `sp_fill`
  eines Viertels des Schirms 0,2 ms; `sp_dim` des ganzen Schirms 1 ms; ein Zeichen der
  mittleren Schrift 0,01 ms. Also: höchstens etwa 60 Leuchtlinien oder 300 einfache Linien
  pro Bild; viele kleine Dinge (Partikel, Punkte, Gitter) als `sp_px_add`, `sp_fill_add`
  oder `sp_line_add`, nicht als Leuchtlinie. Keine Schleife über alle Pixel in deinem Code.
  Am PC zeigt `host` die mittlere Zeichenzeit; mit Prüfwerkzeugen gebaut ist sie dort etwa
  so lang wie am Gerät ohne. Bleib dort unter 6000 µs im Mittel.
- **Zeit:** `update` bekommt `dt` in Sekunden (0,012 bis 0,05). Rechne Bewegungen mit `dt`,
  nicht pro Bild.
- **Runde Ecken:** Das Display hat runde Ecken mit Radius 42. Bei y = 0 fehlen links und
  rechts je 42 Pixel, bei y = 8 noch 17, bei y = 20 noch 6. Nichts Wichtiges dorthin: kein
  Text, keine Zahl, kein Teil des Spielfelds, in dem gespielt wird. `sp_hud_row` setzt die
  Anzeige oben richtig. Prüfe jedes Bild mit `tools/shot.py --corners`.
- **Anzeige:** oben `sp_hud_row("SCORE", ..., ...)` mit bis zu drei Kästen (was das Original
  oben zeigt: Punkte, Leben, Level, Kombo). Das Spielfeld beginnt darunter (y = 44). Hinweise
  und Meldungen mit `sp_banner`, Balken mit `sp_bar`.
- **Ton:** die fertigen `sp_sfx_*`, eigene kurze Folgen mit `sp_tone`/`sp_sweep`/`sp_noise`
  nach dem Vorbild des Originals (dort `playTone` o. ä.). Sparsam: nicht in jedem Bild.
- **`.icon`:** ein kleines bewegtes Bild für die Karte im Menü, um `(cx, cy)` in höchstens
  200×96 Pixeln (das Fenster ist 200×100): eine Miniatur des Spiels, wie die Vorschau auf den
  Karten der Startseite. Billig halten (unter 1 ms).
- **`.verdict`:** die Überschrift des Game-Over-Bilds wie im Original („CRASHED“, „SHORT
  CIRCUIT“, „SWALLOWED“ ...); darf vom Ende abhängen.
- **`.unit`, `.decimals`:** stehen im Platzhalter schon richtig.

## Bauen und prüfen am PC

Arbeite in einem eigenen Ordner im Scratchpad (steht in deinem Auftrag). Nur dein Spiel bauen
(es ist dann Spiel 0), damit halbfertige Dateien anderer nicht stören:

    cd sparkade            # der Ordner dieses Repos
    ONLY=NAME tools/host.sh DEIN_ORDNER/host            # mit Prüfung auf Speicherfehler
    cd DEIN_ORDNER
    ./host 'g0,0; w120 sbild1; +l w30 -l b w60 sbild2; p'
    python3 ../tools/shot.py --corners --sheet blatt.png bild1.ppm bild2.ppm

Die Skriptsprache steht oben in `tools/host.c`: `g0,M;` startet in Modus M (0, 1, 2), `wN`
wartet N Bilder (1/60 s), `u d l r a b c` tippen, `+x`/`-x` halten und loslassen, `sNAME;`
speichert ein Bild, `p` druckt Zustand und Punkte, `x` läuft bis zum Spielende. Sieh dir die
Bilder mit dem Read-Werkzeug an.

**Selbst spielender Test (Pflicht):** Schreibe in deinem Ordner eine Datei `bot.c`, die
`uint32_t sp_test_buttons(int frame)` definiert und das Spiel halbwegs sinnvoll spielt (sie
darf Variablen deines Spiels lesen, die du unter `#ifdef SP_HOST` nicht-`static` machst oder
über eine kleine Funktion herausgibst). Baue mit `ONLY=NAME tools/host.sh DEIN_ORDNER/host
DEIN_ORDNER/bot.c` und lass es in allen drei Modi laufen (`g0,0; x p`, `g0,1; x p`,
`g0,2; x p`): Das Spiel muss ohne Fehlermeldung der Prüfwerkzeuge bis zum Game Over kommen,
die Punktzahl muss plausibel sein, und ein langer Lauf (mehrere Minuten Spielzeit, auch
späte Level/Wellen) darf nicht abstürzen. Prüfe außerdem von Hand per Skript: das Game-Over-
Bild des Gerüsts (`x w60 sover;`), einen zweiten Start danach (`b`), und das Verlassen mit
A + B (`+a+b w80 -a-b p` muss Zustand 1 zeigen).

## Abgabe (deine letzte Nachricht, kurz, auf Deutsch)

- Belegung der Tasten.
- Was vom Original übernommen ist und was du bewusst geändert oder weggelassen hast.
- Was du geprüft hast: Modi, Bot-Läufe mit erreichten Punkten, Zeichenzeit im Mittel und
  höchstens, Größe der statischen Daten (`size` der Objektdatei) und was aus `sp_alloc` kommt.
- Pfade zu 3 bis 4 Bildern (Blatt mit `--corners`), die du selbst angesehen hast.
- Was nicht geprüft oder nicht schön ist. Nichts beschönigen.

Nicht committen, nicht pushen. Kein Zugriff auf /dev/ttyACM* und keine UF2 auf ein Laufwerk
kopieren: Den Bau fürs Gerät und den Test im Emulator macht der Auftraggeber am Ende für
alle Spiele zusammen.
