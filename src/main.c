/*
 * main.c - glowny program uruchamiajacy symulacje metra
 */

#include "common.h"
#include "config.h"
#include "ipc.h"
#include "logger.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

// Flaga ustawiana przez obsluge sygnalu (SIGINT po Ctrl+C lub SIGTERM z polecenia kill).
// Typ volatile sig_atomic_t gwarantuje bezpieczny zapis i odczyt podczas przerwania sygnalem.
static volatile sig_atomic_t przerwano_sygnalem = 0;

// Struktura zbierajaca wszystkie zasoby utworzone przez main, zeby latwo je posprzatac w jednym miejscu
typedef struct {
    int shmid;
    StanStacji *stan;
    int semid;
    int msgid_kasa;
    int msgid_pociag;
    char sciezka_fifo[MAX_DLUGOSC_SCIEZKI];
    bool fifo_utworzone;
    bool logger_polaczony;
    pid_t pid_loggera;
    pid_t pid_zawiadowca;
    pid_t pid_kasa;
    pid_t pid_generator;
    pid_t pid_maszynistow[MAX_POCIAGOW];
    int liczba_maszynistow;
} ZasobyMain;

// Funkcja wywolywana automatycznie przez Linux po nacisnieciu Ctrl+C (SIGINT) lub SIGTERM.
// Wewnatrz obslugi sygnalu NIE wolno wywolywac printf ani IPC - zapisujemy tu tylko numer sygnalu
static void obsluga_sygnalu_konca(int numer_sygnalu) {
    przerwano_sygnalem = numer_sygnalu;
}

// Rejestruje nasza obsluge dla SIGINT (Ctrl+C) oraz SIGTERM (kill) za pomoca sigaction()
static int zainstaluj_obsluge_sygnalow(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = obsluga_sygnalu_konca; // funkcja, ktora uruchomi sie po nadejsciu sygnalu
    sigemptyset(&sa.sa_mask); // podczas obslugi nie blokujemy dodatkowych sygnalow
    sa.sa_flags = 0; // brak dodatkowych opcji (domyslne zachowanie)

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        ostrzezenie_systemowe("main: sigaction(SIGINT)");
        return -1;
    }
    if (sigaction(SIGTERM, &sa, NULL) == -1) {
        ostrzezenie_systemowe("main: sigaction(SIGTERM)");
        return -1;
    }
    return 0;
}

// Odbiera zakonczony proces potomny przez waitpid(), zeby nie zostal proces zombie
static void odbierz_proces(pid_t *pid, const char *nazwa) {
    if (pid == NULL || *pid <= 0) {
        return;
    }

    int status_dziecka = 0;
    while (waitpid(*pid, &status_dziecka, 0) == -1) {
        if (errno == EINTR) {
            continue; // przerwal sygnal - czekamy dalej na dziecko
        }
        ostrzezenie_systemowe(nazwa);
        break;
    }
    *pid = -1;
}

// Sprzata w bezpiecznej kolejnosci wszystkie zasoby, ktore zdazyly powstac
// (najpierw generator i procesy robocze, potem logger i FIFO, na koncu MSG, SEM i SHM)
static void posprzataj_zasoby(ZasobyMain *z) {
    // 1. Dajemy wszystkim procesom potomnym znak zakonczenia w pamieci dzielonej
    if (z->stan != NULL && z->semid != -1) {
        sem_opusc(z->semid, SEM_SHM);
        z->stan->koniec_symulacji = true;
        sem_podnies(z->semid, SEM_SHM);
    }

    // 2. Odbieramy generator (on najpierw odbierze wszystkich pasazerow w swoim 2. watku!)
    odbierz_proces(&z->pid_generator, "main: waitpid(generator)");

    // 3. Odbieramy wszystkich uruchomionych maszynistow
    for (int i = 0; i < z->liczba_maszynistow; i++) {
        odbierz_proces(&z->pid_maszynistow[i], "main: waitpid(maszynista)");
    }
    z->liczba_maszynistow = 0;

    // 4. Budzimy Kase spiaca w msgrcv() koperta z pid_pasazera == 0 (prawdziwy pasazer ma getpid() > 0)
    if (z->pid_kasa > 0 && z->msgid_kasa != -1) {
        KomunikatKasa zamkniecie;
        memset(&zamkniecie, 0, sizeof(zamkniecie));
        zamkniecie.mtype = MSG_TYP_VIP;
        zamkniecie.pid_pasazera = 0; // umowny sygnal dla kasa.c: "zamknij okienko i zakoncz"
        msg_wyslij(z->msgid_kasa, &zamkniecie, sizeof(zamkniecie));
    }
    odbierz_proces(&z->pid_kasa, "main: waitpid(kasa)");

    // 5. Budzimy Zawiadowce spiacego na SEM_ZAWIADOWCA_ZADANIE (zobaczy koniec_symulacji == true) i odbieramy go
    if (z->pid_zawiadowca > 0 && z->semid != -1) {
        sem_podnies(z->semid, SEM_ZAWIADOWCA_ZADANIE);
    }
    odbierz_proces(&z->pid_zawiadowca, "main: waitpid(zawiadowca)");

    // 6. Zamykamy nasz koniec FIFO -> read() w logger.c dostaje 0 (EOF) i logger sam konczy prace
    if (z->logger_polaczony) {
        logger_rozlacz();
        z->logger_polaczony = false;
    } else if (z->pid_loggera > 0) {
        // Jesli nie zdazylismy otworzyc FIFO, przerywamy loggera przez SIGTERM, zeby nie czekal wiecznie
        kill(z->pid_loggera, SIGTERM);
    }

    // 7. Odbieramy proces loggera przez waitpid(), zeby nie zostal zaden proces zombie
    odbierz_proces(&z->pid_loggera, "main: waitpid(logger)");

    // 8. Usuwamy plik potoku FIFO z katalogu /tmp
    if (z->fifo_utworzone) {
        if (unlink(z->sciezka_fifo) == -1) {
            ostrzezenie_systemowe("main: unlink(FIFO)");
        }
        z->fifo_utworzone = false;
    }

    // 9. Usuwamy zasoby IPC z systemu Linux (kazda funkcja sama ignoruje -1 lub NULL)
    msg_usun(z->msgid_pociag);
    z->msgid_pociag = -1;

    msg_usun(z->msgid_kasa);
    z->msgid_kasa = -1;

    sem_usun(z->semid);
    z->semid = -1;

    shm_odlacz(z->stan);
    z->stan = NULL;

    shm_usun(z->shmid);
    z->shmid = -1;
}

// Uruchamia osobny proces loggera przez fork() + execv() i zwraca jego PID (lub -1 przy bledzie)
static pid_t uruchom_loggera(char *sciezka_fifo, char *plik_logow, bool uzyj_kolorow) {
    pid_t pid = fork(); // klonujemy proces main: w dziecku pid==0, w rodzicu pid==PID dziecka
    if (pid == -1) {
        return -1; // nie udalo sie utworzyc nowego procesu
    }

    if (pid == 0) {
        // Ten blok wykonuje WYLACZNIE proces potomny (dziecko)
        char program[] = "./bin/logger";
        // execv() przekazuje tylko napisy, wiec zamieniamy bool na tekst "1" lub "0"
        char tryb_koloru[2];
        if (uzyj_kolorow) {
            tryb_koloru[0] = '1';
        } else {
            tryb_koloru[0] = '0';
        }
        tryb_koloru[1] = '\0'; // znak konca napisu

        // Tablica argv[] dla procesu logger.c (musi konczyc sie NULL!)
        char *argumenty[] = {
            program,      // argv[0]
            sciezka_fifo, // argv[1]
            plik_logow,   // argv[2]
            tryb_koloru,  // argv[3]
            NULL          // koniec listy argumentow dla execv()
        };

        execv(program, argumenty); // podmienia kod dziecka na program ./bin/logger
        // Tutaj program dojdzie TYLKO jesli execv() zawiodlo (np. brak pliku ./bin/logger)
        blad_krytyczny("main: execv(./bin/logger)");
    }

    // Ten wiersz wykonuje WYLACZNIE rodzic - zwracamy PID uruchomionego loggera
    return pid;
}

// Funkcja uruchamiajaca prosty program potomny bez argumentow przez fork() + execv()
// (uzywana do ./bin/zawiadowca, ./bin/kasa oraz ./bin/generator). Zwraca PID lub -1 przy bledzie.
static pid_t uruchom_program(const char *sciezka_programu) {
    pid_t pid = fork();
    if (pid == -1) {
        return -1;
    }

    if (pid == 0) {
        // Kopiujemy sciezke do zwyklej tablicy char[], bo execv() wymaga tablicy char*[]
        char program[MAX_DLUGOSC_SCIEZKI];
        snprintf(program, sizeof(program), "%s", sciezka_programu);

        char *argumenty[] = {
            program, // argv[0]
            NULL     // koniec listy argumentow dla execv()
        };

        execv(program, argumenty); // podmienia proces dziecka na wskazany program
        blad_krytyczny(sciezka_programu);
    }

    return pid;
}

// Uruchamia program potomny przekazujac mu jeden argument liczbowy w argv[1] (np. numer pociagu)
static pid_t uruchom_program_z_numerem(const char *sciezka_programu, int numer) {
    pid_t pid = fork();
    if (pid == -1) {
        return -1;
    }

    if (pid == 0) {
        char program[MAX_DLUGOSC_SCIEZKI];
        char numer_tekst[16];
        snprintf(program, sizeof(program), "%s", sciezka_programu);
        snprintf(numer_tekst, sizeof(numer_tekst), "%d", numer);

        char *argumenty[] = {
            program,     // argv[0]
            numer_tekst, // argv[1] = np. "1", "2", "3"
            NULL
        };

        execv(program, argumenty);
        blad_krytyczny(sciezka_programu);
    }

    return pid;
}

int main(int argc, char *argv[]) {
    Konfiguracja cfg;

    // 1. Wpisujemy bezpieczne wartosci domyslne
    ustaw_domyslna_konfiguracje(&cfg);

    // 2. Nadpisujemy je tym, co uzytkownik podal w terminalu (np. -n 4 -p 12)
    int wynik_argumentow = wczytaj_argumenty(argc, argv, &cfg);
    if (wynik_argumentow == 1) {
        // Uzytkownik wpisal -h (pomoc) - konczymy normalnie
        return EXIT_SUCCESS;
    }
    if (wynik_argumentow < 0) {
        return EXIT_FAILURE;
    }

    // 3. Sprawdzamy, czy podane liczby maja sens i czy miescimy sie w limicie procesow
    if (sprawdz_konfiguracje(&cfg) != 0) {
        return EXIT_FAILURE;
    }

    // 4. Wypisujemy aktywna konfiguracje i rejestrujemy obsluge sygnalow Ctrl+C / SIGTERM
    wypisz_konfiguracje(&cfg);
    if (zainstaluj_obsluge_sygnalow() != 0) {
        return EXIT_FAILURE;
    }

    // Inicjalizujemy strukture zasobow bezpiecznymi wartosciami (-1 / NULL / false)
    ZasobyMain zasoby;
    memset(&zasoby, 0, sizeof(zasoby));
    zasoby.shmid = -1;
    zasoby.stan = NULL;
    zasoby.semid = -1;
    zasoby.msgid_kasa = -1;
    zasoby.msgid_pociag = -1;
    zasoby.pid_loggera = -1;
    zasoby.pid_zawiadowca = -1;
    zasoby.pid_kasa = -1;
    zasoby.pid_generator = -1;
    for (int i = 0; i < MAX_POCIAGOW; i++) {
        zasoby.pid_maszynistow[i] = -1;
    }

    // 5. Tworzymy klucz IPC oraz segment pamieci dzielonej (uprawnienia 0600)
    key_t klucz_shm = utworz_klucz_ipc(ID_PAMIEC_DZIELONA);
    if (klucz_shm == (key_t)-1) {
        return EXIT_FAILURE;
    }

    if (shm_utworz(klucz_shm, &zasoby.shmid, &zasoby.stan) != 0) {
        return EXIT_FAILURE;
    }

    // 6. Tworzymy klucz IPC oraz zestaw semaforow (uprawnienia 0600)
    key_t klucz_sem = utworz_klucz_ipc(ID_SEMAFORY);
    if (klucz_sem == (key_t)-1) {
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    zasoby.semid = sem_utworz(klucz_sem);
    if (zasoby.semid == -1) {
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    // 7. Tworzymy dwie kolejki komunikatow: dla Kasy ('K') i dla Pociagu ('T'), uprawnienia 0600
    key_t klucz_kasa = utworz_klucz_ipc(ID_KOLEJKA_KASA);
    key_t klucz_pociag = utworz_klucz_ipc(ID_KOLEJKA_POCIAG);
    if (klucz_kasa == (key_t)-1 || klucz_pociag == (key_t)-1) {
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    zasoby.msgid_kasa = msg_utworz(klucz_kasa);
    if (zasoby.msgid_kasa == -1) {
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    zasoby.msgid_pociag = msg_utworz(klucz_pociag);
    if (zasoby.msgid_pociag == -1) {
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    // Zapisujemy konfiguracje i nasz PID w pamieci dzielonej (pod ochrona semafora SEM_SHM)
    sem_opusc(zasoby.semid, SEM_SHM);
    zasoby.stan->cfg = cfg;
    zasoby.stan->pid_main = getpid();
    sem_podnies(zasoby.semid, SEM_SHM);

    // 8. Tworzymy unikalna nazwe potoku FIFO (z naszym UID i PID, zeby nie kolidowac na torusie)
    snprintf(zasoby.sciezka_fifo, sizeof(zasoby.sciezka_fifo), "%s_%u_%d",
             PREFIKS_FIFO_LOG, (unsigned int)getuid(), (int)getpid());

    sem_opusc(zasoby.semid, SEM_SHM);
    snprintf(zasoby.stan->sciezka_fifo, sizeof(zasoby.stan->sciezka_fifo), "%s", zasoby.sciezka_fifo);
    sem_podnies(zasoby.semid, SEM_SHM);

    // mkfifo() tworzy specjalny plik potoku nazwanego z uprawnieniami 0600
    if (mkfifo(zasoby.sciezka_fifo, UPRAWNIENIA_PLIKU) == -1) {
        ostrzezenie_systemowe("main: mkfifo");
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }
    zasoby.fifo_utworzone = true;

    // 9. Uruchamiamy osobny proces ./bin/logger przez fork() + execv()
    zasoby.pid_loggera = uruchom_loggera(zasoby.sciezka_fifo, cfg.plik_logow, cfg.uzyj_kolorow);
    if (zasoby.pid_loggera == -1) {
        ostrzezenie_systemowe("main: fork(logger)");
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    sem_opusc(zasoby.semid, SEM_SHM);
    zasoby.stan->pid_logger = zasoby.pid_loggera;
    sem_podnies(zasoby.semid, SEM_SHM);

    // 10. Otwieramy nasz koniec FIFO do zapisu (budzi loggera czekajacego w O_RDONLY)
    if (logger_polacz(zasoby.sciezka_fifo) != 0) {
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }
    zasoby.logger_polaczony = true;

    logger_wyslij(ROLA_MAIN, "Utworzono IPC: SHM=%d (%zu B), SEM=%d (%d sem.), MSG_KASA=%d, MSG_POCIAG=%d.",
                  zasoby.shmid, sizeof(StanStacji), zasoby.semid, LICZBA_SEMAFOROW,
                  zasoby.msgid_kasa, zasoby.msgid_pociag);

    // 11. Uruchamiamy wszystkie procesy symulacji: Zawiadowce, Kase, N Maszynistow i Generator
    zasoby.pid_zawiadowca = uruchom_program("./bin/zawiadowca");
    if (zasoby.pid_zawiadowca == -1) {
        ostrzezenie_systemowe("main: fork(zawiadowca)");
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    zasoby.pid_kasa = uruchom_program("./bin/kasa");
    if (zasoby.pid_kasa == -1) {
        ostrzezenie_systemowe("main: fork(kasa)");
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    for (int i = 0; i < cfg.liczba_pociagow; i++) {
        pid_t pid_m = uruchom_program_z_numerem("./bin/maszynista", i + 1);
        if (pid_m == -1) {
            ostrzezenie_systemowe("main: fork(maszynista)");
            posprzataj_zasoby(&zasoby);
            return EXIT_FAILURE;
        }
        zasoby.pid_maszynistow[i] = pid_m;
        zasoby.liczba_maszynistow++;
    }

    zasoby.pid_generator = uruchom_program("./bin/generator");
    if (zasoby.pid_generator == -1) {
        ostrzezenie_systemowe("main: fork(generator)");
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    sem_opusc(zasoby.semid, SEM_SHM);
    zasoby.stan->pid_zawiadowca = zasoby.pid_zawiadowca;
    zasoby.stan->pid_kasa = zasoby.pid_kasa;
    zasoby.stan->pid_generator = zasoby.pid_generator;
    for (int i = 0; i < zasoby.liczba_maszynistow; i++) {
        zasoby.stan->pid_maszynistow[i] = zasoby.pid_maszynistow[i];
    }
    sem_podnies(zasoby.semid, SEM_SHM);

    logger_wyslij(ROLA_MAIN, "Uruchomiono procesy: Zawiadowca=%d, Kasa=%d, Generator=%d, Maszynistow=%d.",
                  (int)zasoby.pid_zawiadowca, (int)zasoby.pid_kasa,
                  (int)zasoby.pid_generator, zasoby.liczba_maszynistow);

    // 12. Czekamy ustalony czas (-d) albo do zakonczenia pracy generatora (gdy podano M > 0)
    if (cfg.czas_symulacji_s > 0) {
        logger_wyslij(ROLA_MAIN, "Symulacja dziala przez %d s (Ctrl+C konczy wczesniej)...",
                      cfg.czas_symulacji_s);
        int kroki = cfg.czas_symulacji_s * 10; // kazdy krok to 100 ms (0.1 s), bez obciazania CPU
        for (int i = 0; i < kroki; i++) {
            if (przerwano_sygnalem != 0) {
                break; // natychmiast przerywamy czekanie po Ctrl+C lub SIGTERM
            }
            czekaj_ms(100);
        }
    } else {
        // Bez limitu -d czekamy az Generator wygeneruje i odbierze wszystkich M pasazerow (lub Ctrl+C)
        while (przerwano_sygnalem == 0) {
            int status_gen = 0;
            pid_t wynik_gen = waitpid(zasoby.pid_generator, &status_gen, WNOHANG);
            if (wynik_gen == zasoby.pid_generator) {
                zasoby.pid_generator = -1; // generator juz zakonczony i odebrany!
                break;
            }
            if (wynik_gen == -1 && errno != EINTR) {
                break;
            }
            czekaj_ms(100);
        }
    }

    if (przerwano_sygnalem != 0) {
        logger_wyslij(ROLA_OSTRZEZENIE, "Otrzymano sygnal %d - zamykam wszystkie procesy i sprzatam zasoby.",
                      (int)przerwano_sygnalem);
    } else {
        logger_wyslij(ROLA_MAIN, "Koncze prace - zamykam wszystkie procesy i sprzatam zasoby.");
    }

    // 13. Jedno wspolne sprzatanie (koniec_symulacji -> generator -> maszynisci -> kasa -> zawiadowca -> logger -> FIFO -> IPC)
    posprzataj_zasoby(&zasoby);

    printf("\n[MAIN] Zakonczono prace. Logi zapisano w pliku: %s\n", cfg.plik_logow);
    return EXIT_SUCCESS;
}
