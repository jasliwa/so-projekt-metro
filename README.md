# Projekt z przedmiotu Systemy Operacyjne 2026/2027

**Temat:** Temat 11 – Metro  
**Autor:** Jakub Śliwa  
**Numer albumu:** 158242  
**Repozytorium GitHub:** https://github.com/jasliwa/so-projekt-metro

---

## 1. Opis zadania

Symulacja działania stacji metra obsługującej pociągi w dwóch kierunkach (A i B). Program będzie napisany w C i podzielony na osobne procesy: Zawiadowcę, Kasę, Maszynistów (pociągi) oraz Pasażerów. Cały przebieg symulacji będzie zapisywany do pliku z logami.

### Parametry symulacji (walidowane przy uruchomieniu)
* `N` – łączna liczba pociągów kursujących na linii,
* `P` – pojemność pojedynczego pociągu (maksymalna liczba pasażerów),
* `R` – maksymalna liczba rowerów w jednym pociągu ($R \le P$),
* `T` – maksymalny czas postoju pociągu na stacji.

### Zasady działania stacji
1. **Pociągi i wejścia:**
   * Na stacji stoi jednocześnie jeden pociąg; bezpośrednio przed jego przyjazdem Zawiadowca informuje pasażerów o kierunku odjazdu (A lub B).
   * Do pociągu prowadzą 3 niezależne wejścia (każde mieści jednocześnie 1 osobę): dwa dla pasażerów z bagażem podręcznym oraz trzecie (na końcu składu) dla pasażerów z rowerami. Pasażerowie ustawiają się do wejść według zasady najkrótszej kolejki.
   * Pociąg odjeżdża co określony czas `T` (lub wcześniej po zapełnieniu / po sygnale od Zawiadowcy). Przed odjazdem Maszynista upewnia się, że na żadnym wejściu nie ma wchodzącego pasażera oraz że nie przekroczono limitów `P` i `R`.
   * Po odjeździe na stację natychmiast wjeżdża kolejny dostępny skład. Pociągi po dotarciu do celu i upływie losowego czasu $T_i$ (innego dla kierunku A i B) wracają na stację i zmieniają kierunek na przeciwny (A $\rightarrow$ B, B $\rightarrow$ A).

2. **Pasażerowie i Kasa:**
   * Pasażerowie w różnym wieku przychodzą na stację w losowych momentach i przed wejściem na peron kupują w Kasie bilet na kierunek A lub B. Kasa rejestruje ID każdej wchodzącej osoby.
   * Osoby **VIP** (ok. 0,5% na każdy kierunek) mają wcześniej wykupiony bilet, nie płacą w kasie oraz wchodzą na stację i do pociągu z pominięciem kolejki oczekujących.
   * **Dzieci poniżej 8. roku życia** mogą wejść do pociągu wyłącznie pod opieką osoby dorosłej (dziecko zajmuje osobne miejsce w pociągu).
   * Przy wejściu do pociągu każdy pasażer okazuje Maszyniście ważny bilet – osoba bez ważnego biletu nie może wsiąść.

3. **Sygnały sterujące Zawiadowcy:**
   * **Sygnał 1:** Pociąg stojący aktualnie na stacji może odjechać z niepełną liczbą pasażerów.
   * **Sygnał 2:** Zamknięcie dworca – pasażerowie nie mogą wejść na dworzec ani wsiąść do żadnego pociągu. Pociągi kończą pracę po rozwiezieniu wszystkich pasażerów.

---

## 2. Propozycje testów mechanizmów komunikacji i synchronizacji


### Test 1: Obciążenie komunikacji z Kasą i obsługa priorytetu VIP
* **Badany mechanizm:** Kolejkowanie komunikatów między wieloma procesami pasażerów a Kasą oraz obsługa priorytetów.
* **Scenariusz:** Jednoczesne uruchomienie dużej liczby procesów pasażerów (np. kilkuset) zgłaszających się w tym samym momencie do Kasy po bilet, z jednoczesnym pojawieniem się pasażerów VIP.
* **Weryfikacja:** Czy mechanizm komunikacji nie ulega zakleszczeniu ani przepełnieniu, czy każda wiadomość dociera do właściwego nadawcy oraz czy pasażerowie VIP są obsługiwani przed zwykłą kolejką.

### Test 2: Synchronizacja 3 wejść do pociągu w momencie nagłego odjazdu (Sygnał 1)
* **Badany mechanizm:** Sekcje krytyczne na 3 wejściach (pojemność 1 osoba na wejście) oraz reakcja na sygnał wymuszonego odjazdu.
* **Scenariusz:** Tłum pasażerów jednocześnie przechodzi przez wszystkie 3 wejścia do pociągu, podczas gdy Zawiadowca wysyła Sygnał 1 wymuszający natychmiastowy odjazd.
* **Weryfikacja:** Czy Maszynista bezpiecznie blokuje nowe wejścia, pozwala dokończyć przejście osobom już znajdującym się w drzwiach i nie dopuszcza do przekroczenia limitów `P` i `R` ani do zakleszczenia.

### Test 3: Atomowość rezerwacji miejsc (limity `P`, `R` oraz reguła dziecka < 8 lat)
* **Badany mechanizm:** Synchronizacja dostępu do współdzielonego stanu pojemności pociągu przy jednoczesnych żądaniach różnych typów pasażerów.
* **Scenariusz:** Mała pojemność składu (np. `P = 5`, `R = 2`) i równoczesne wsiadanie dużej grupy pasażerów z rowerami oraz par dorosły + dziecko (< 8 lat).
* **Weryfikacja:** Czy przy 1 pozostałym wolnym miejscu para dorosły + dziecko nie zostaje rozdzielona i nie blokuje kolejki dla pozostałych pasażerów oraz czy limity `P` i `R` nigdy nie są przekraczane.

### Test 4: Zamknięcie stacji (Sygnał 2), wygaszanie procesów i zwalnianie zasobów IPC
* **Badany mechanizm:** Propagacja sygnału zakończenia do procesów potomnych oraz sprzątanie struktur IPC.
* **Scenariusz:** W trakcie dużego ruchu (pociągi w trasie, pasażerowie w kolejce do Kasy i na peronie) Zawiadowca wysyła Sygnał 2.
* **Weryfikacja:** Czy procesy pasażerów oczekujących na blokujących wywołaniach (semafory/kolejki) poprawnie się wybudzają i kończą bez zakleszczenia, czy pociągi rozwożą pasażerów przed zakończeniem pracy oraz czy po wyjściu programu nie pozostają procesy zombie ani niezwolnione zasoby IPC.
