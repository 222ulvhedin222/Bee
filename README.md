# Pszczoly - tylko dla wtajemniczonych

Licznik pszczół (Biting Swarm) – addon Nexus do Guild Wars 2.

## Co robi
- **Okno z listą** wszystkich graczy w squadzie, którzy mają pszczoły, posortowane od największej liczby stacków. Przy 0 gracz znika z listy.
- **Krąg pod nogami i liczba nad głową przy każdym graczu z pszczołami**, z linią od stóp do liczby. Twoja pozycja pochodzi z gry (MumbleLink), pozycje innych graczy z ArcDPS.
- Gdy ArcDPS nie poda pozycji gracza, jego stacki pokazują się w tabelce pod Twoją postacią. Linijka „Pozycje z ArcDPS” w oknie mówi, czy pozycje przychodzą.
- **Kolory:** 1–7 zielony, 8–10 pomarańczowy, 11+ czerwony (progi da się zmienić w opcjach).
- **Ostatnie zmiany**: log „gracz 3 -> 4” z godziną.
- **Test progów**: przelicza krąg 0→14 co 0,8 s albo daje podgląd ręczny suwakiem.

## Instalacja
1. Wymagane: Nexus + ArcDPS + addon **ArcDPS Integration** z biblioteki Nexus.
2. Pobierz `BeeTracker.dll` z [najnowszego wydania](https://github.com/222ulvhedin222/Bee/releases/latest) i skopiuj do `Guild Wars 2/addons/`.
   Kolejne wersje Nexus pobiera sam (aktualizacje z GitHub Releases).
3. Włącz w bibliotece Nexus. Przełączanie okna: `ALT+SHIFT+B` (zmienisz w ustawieniach Nexus), albo menu kontekstowe Quick Access.

## Wybór buffa
Domyślnie śledzony jest buff **Biting Swarm (ID 79526)**. Jeśli to złapie coś innego,
w opcjach otwórz **„Buffy widziane na graczach”** po pierwszym pullu i kliknij właściwy, żeby przypiąć jego ID.

## Kalibracja
- Krąg jest za wysoko/nisko → „Przesunięcie kręgu w pionie”.
- Krąg ucieka w bok przy obracaniu kamery → zaznacz „Odwróć oś X”.
- Licznik różni się od gry → porównaj na dwóch pullach. ArcDPS nie przekazuje na żywo części zdarzeń buffów,
  więc stacki bez zdarzenia usunięcia wygasają według czasu trwania z chwili nałożenia.

## Diagnostyka i debug

W oknie pluginu:
- **Zdarzenia ArcDPS** – ile zdarzen przyszlo kanalem squad/local i ile dotyczylo pszczol.
- **Tryb debug** – zapisuje kazde zdarzenie ArcDPS do `addons/BeeTracker/debug-RRRRMMDD-GGMMSS.csv` (plik rosnie szybko, wlaczaj tylko na jedna walke).
- **Eksportuj diagnostyke** – zapisuje `addons/BeeTracker/diagnostyka.txt` (ustawienia, statystyki, gracze, ostatnie zdarzenia pszczol) i kopiuje tekst do schowka.

## Budowanie
```
cmake -S . -B build -A x64
cmake --build build --config Release
```
Nexus.h (MIT, Raidcore) w `include/`, Dear ImGui 1.80 w `third_party/imgui`.

## Wydawanie nowej wersji
1. Podbij `g_def.Version` w `src/main.cpp`.
2. Wpisz opis do `RELEASE_NOTES.md`.
3. Utwórz release z tagiem w formacie `1.0.2.0` (taki sam jak wersja). Automat zbuduje `BeeTracker.dll`, dołączy go i wpisze notkę z `RELEASE_NOTES.md`.

## Test na prawdziwych walkach
`tests/replay.cpp` odtwarza logi ArcDPS (rozpakowane `.zevtc`) przez logikę liczenia z `src/bee_core.h`
i po każdym zdarzeniu porównuje liczbę stacków z tym, co było w grze.
```
cmake -S tests -B build-tests && cmake --build build-tests
./build-tests/replay 79526 walka1.evtc walka2.evtc
```
Logów nie trzymamy w repo – zawierają nazwy graczy.
