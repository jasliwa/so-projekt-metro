/*
 * ipc.c - implementacja mechanizmow IPC (pamiec dzielona SHM, semafory SEM, kolejki MSG)
 */

#include "ipc.h"

#include <errno.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/sem.h>
#include <sys/shm.h>

// Program musi sam zdefiniowac unie semun
// (przekazujemy ja jako 4. argument do semctl przy ustawianiu wartosci semafora)
union semun {
    int val;    // pojedyncza wartosc dla komendy SETVAL
    struct semid_ds *buf;    // bufor dla IPC_STAT / IPC_SET
    unsigned short *array;  // tablica wartosci dla GETALL / SETALL
};

// Generuje unikalny klucz IPC na podstawie katalogu projektu (".") i pojedynczego znaku
key_t utworz_klucz_ipc(char id_projektu) {
    key_t klucz = ftok(SCIEZKA_KLUCZA_IPC, (int)id_projektu);
    if (klucz == (key_t)-1) {
        ostrzezenie_systemowe("ipc: ftok");
        return (key_t)-1;
    }
    return klucz;
}

/* ==================== PAMIEC DZIELONA (SHM) ==================== */

// Tworzy segment pamieci dzielonej (0600), podpina go do procesu main i zeruje zawartosc
int shm_utworz(key_t klucz, int *out_shmid, StanStacji **out_stan) {
    if (out_shmid == NULL || out_stan == NULL) {
        return -1;
    }

    // shmget() tworzy nowy segment (IPC_CREAT) z minimalnymi uprawnieniami 0600
    int shmid = shmget(klucz, sizeof(StanStacji), IPC_CREAT | UPRAWNIENIA_IPC);
    if (shmid == -1) {
        ostrzezenie_systemowe("ipc: shmget(utworz)");
        return -1;
    }

    // shmat() podpina segment pod nasz adres pamieci; uwaga: blad to (void *)-1, nie NULL!
    void *adres = shmat(shmid, NULL, 0);
    if (adres == (void *)-1) {
        ostrzezenie_systemowe("ipc: shmat(utworz)");
        shmctl(shmid, IPC_RMID, NULL); // sprzatamy utworzony segment przy bledzie
        return -1;
    }

    // Zerujemy cala pamiec dzielona i ustawiamy poczatkowy stan stacji
    StanStacji *stan = (StanStacji *)adres;
    memset(stan, 0, sizeof(*stan));
    stan->aktywny_pociag_id  = -1; // -1 oznacza, ze na stacji nie stoi jeszcze zaden pociag
    stan->ogloszony_kierunek = KIERUNEK_BRAK;

    *out_shmid = shmid;
    *out_stan  = stan;
    return 0;
}

// Otwiera istniejacy segment pamieci dzielonej i podpina go (dla procesow potomnych)
int shm_dolacz(key_t klucz, int *out_shmid, StanStacji **out_stan) {
    if (out_shmid == NULL || out_stan == NULL) {
        return -1;
    }

    // Bez IPC_CREAT - dolaczamy tylko do segmentu juz utworzonego przez main
    int shmid = shmget(klucz, sizeof(StanStacji), UPRAWNIENIA_IPC);
    if (shmid == -1) {
        ostrzezenie_systemowe("ipc: shmget(dolacz)");
        return -1;
    }

    void *adres = shmat(shmid, NULL, 0);
    if (adres == (void *)-1) {
        ostrzezenie_systemowe("ipc: shmat(dolacz)");
        return -1;
    }

    *out_shmid = shmid;
    *out_stan  = (StanStacji *)adres;
    return 0;
}

// Odlacza pamiec dzielona od przestrzeni adresowej procesu (shmdt)
int shm_odlacz(StanStacji *stan) {
    if (stan == NULL) {
        return 0;
    }

    if (shmdt((const void *)stan) == -1) {
        ostrzezenie_systemowe("ipc: shmdt");
        return -1;
    }
    return 0;
}

// Oznacza segment pamieci dzielonej do usuniecia z systemu (IPC_RMID)
int shm_usun(int shmid) {
    if (shmid == -1) {
        return 0;
    }

    if (shmctl(shmid, IPC_RMID, NULL) == -1) {
        ostrzezenie_systemowe("ipc: shmctl(IPC_RMID)");
        return -1;
    }
    return 0;
}

/* ==================== SEMAFORY (SEM) ==================== */

// Tworzy zestaw 7 semaforow (uprawnienia 0600) i wpisuje im wartosci poczatkowe
int sem_utworz(key_t klucz) {
    // semget() tworzy zestaw o rozmiarze LICZBA_SEMAFOROW z uprawnieniami 0600
    int semid = semget(klucz, LICZBA_SEMAFOROW, IPC_CREAT | UPRAWNIENIA_IPC);
    if (semid == -1) {
        ostrzezenie_systemowe("ipc: semget(utworz)");
        return -1;
    }

    // Wartosci poczatkowe (kolejnosc dokladnie taka sama jak w enum IndeksSemafora)
    int wartosci_startowe[LICZBA_SEMAFOROW] = {
        1, // SEM_SHM                - klodka na pamiec dzielona (1 = otwarta)
        1, // SEM_STACJA             - tor na stacji (1 = wolny dla jednego pociagu)
        1, // SEM_WEJSCIE_0          - wejscie #1 bagaz podreczny (1 = puste)
        1, // SEM_WEJSCIE_1          - wejscie #2 bagaz podreczny (1 = puste)
        1, // SEM_WEJSCIE_2          - wejscie #3 tylne dla rowerow (1 = puste)
        0, // SEM_ZAWIADOWCA_ZADANIE - 0 = Zawiadowca spi, dopoki pociag go nie obudzi
        0  // SEM_KIERUNEK_OGLOSZONY - 0 = Maszynista czeka, az Zawiadowca oglosi A/B
    };

    // Ustawiamy wartosc startowa kazdego semafora w zestawie przez semctl(..., SETVAL, ...)
    for (int i = 0; i < LICZBA_SEMAFOROW; i++) {
        union semun arg;
        arg.val = wartosci_startowe[i];
        if (semctl(semid, i, SETVAL, arg) == -1) {
            ostrzezenie_systemowe("ipc: semctl(SETVAL)");
            semctl(semid, 0, IPC_RMID); // sprzatamy zestaw, jesli cos poszlo nie tak
            return -1;
        }
    }

    return semid;
}

// Pobiera ID istniejacego zestawu semaforow (wywoluja procesy potomne)
int sem_dolacz(key_t klucz) {
    // Bez IPC_CREAT - otwieramy tylko zestaw utworzony wczesniej przez main
    int semid = semget(klucz, LICZBA_SEMAFOROW, UPRAWNIENIA_IPC);
    if (semid == -1) {
        ostrzezenie_systemowe("ipc: semget(dolacz)");
        return -1;
    }
    return semid;
}

// Wspolna funkcja pomocnicza (widoczna tylko w tym pliku): zmienia semafor o 'zmiana' (-1 lub +1)
static int sem_zmien(int semid, int nr_semafora, short zmiana) {
    if (semid == -1 || nr_semafora < 0 || nr_semafora >= LICZBA_SEMAFOROW) {
        return -1;
    }

    // Struktura opisujaca pojedyncza operacje dla funkcji systemowej semop()
    struct sembuf operacja;
    operacja.sem_num = (unsigned short)nr_semafora; // ktory semafor z tablicy (0..6)
    operacja.sem_op = zmiana;                      // -1 = opusc (czekaj), +1 = podnies (zwolnij)
    operacja.sem_flg = 0;                           // 0 = normalne zachowanie (usypia, gdy trzeba)

    // Petla ponawia semop(), jesli zostalo przerwane przez sygnal (EINTR)
    while (semop(semid, &operacja, 1) == -1) {
        if (errno == EINTR) {
            continue;
        }
        ostrzezenie_systemowe("ipc: semop");
        return -1;
    }
    return 0;
}

// Opuszcza semafor o 1 (zajmuje dostep do pamieci dzielonej, np. SEM_SHM; ponawia po EINTR)
int sem_opusc(int semid, int nr_semafora) {
    return sem_zmien(semid, nr_semafora, -1);
}

// Czeka w uspieniu na semafor (0% CPU), ale po sygnale (Ctrl+C) od razu wraca z kodem 1
// (uzywane przy dluzszym czekaniu, np. Zawiadowca na wjazd pociagu albo Maszynista na wolny tor)
int sem_czekaj(int semid, int nr_semafora) {
    if (semid == -1 || nr_semafora < 0 || nr_semafora >= LICZBA_SEMAFOROW) {
        return -1;
    }

    struct sembuf operacja;
    operacja.sem_num = (unsigned short)nr_semafora;
    operacja.sem_op = -1; // -1 = czekaj w uspieniu, az ktos podniesie semafor
    operacja.sem_flg = 0;

    if (semop(semid, &operacja, 1) == -1) {
        if (errno == EINTR) {
            return 1; // przerwane sygnalem (np. Ctrl+C) - proces moze zakonczyc prace
        }
        if (errno != EIDRM && errno != EINVAL) {
            ostrzezenie_systemowe("ipc: semop(czekaj)");
        }
        return -1;
    }
    return 0;
}

// Podnosi semafor o 1 (zwalnia dostep i budzi czekajacy proces)
int sem_podnies(int semid, int nr_semafora) {
    return sem_zmien(semid, nr_semafora, +1);
}

// Usuwa caly zestaw semaforow z systemu Linux (IPC_RMID)
int sem_usun(int semid) {
    if (semid == -1) {
        return 0;
    }

    // Przy IPC_RMID drugi argument (nr semafora) jest ignorowany, wiec podajemy 0
    if (semctl(semid, 0, IPC_RMID) == -1) {
        ostrzezenie_systemowe("ipc: semctl(IPC_RMID)");
        return -1;
    }
    return 0;
}

/* ==================== KOLEJKI KOMUNIKATOW (MSG) ==================== */

// Tworzy nowa kolejke komunikatow z uprawnieniami 0600 (wywoluje tylko main)
int msg_utworz(key_t klucz) {
    // msgget() tworzy kolejke w jadrze Linuksa (IPC_CREAT) tylko dla wlasciciela (0600)
    int msgid = msgget(klucz, IPC_CREAT | UPRAWNIENIA_IPC);
    if (msgid == -1) {
        ostrzezenie_systemowe("ipc: msgget(utworz)");
        return -1;
    }
    return msgid;
}

// Pobiera ID istniejacej kolejki komunikatow (wywoluja procesy potomne)
int msg_dolacz(key_t klucz) {
    // Bez IPC_CREAT - otwieramy tylko kolejke utworzona wczesniej przez main
    int msgid = msgget(klucz, UPRAWNIENIA_IPC);
    if (msgid == -1) {
        ostrzezenie_systemowe("ipc: msgget(dolacz)");
        return -1;
    }
    return msgid;
}

// Wysyla strukture do kolejki komunikatow przez msgsnd()
int msg_wyslij(int msgid, const void *komunikat, size_t rozmiar_caly) {
    // Sprawdzamy, czy mamy poprawne ID kolejki, adres struktury i rozmiar wiekszy niz samo mtype
    if (msgid == -1 || komunikat == NULL || rozmiar_caly <= sizeof(long)) {
        return -1;
    }

    // msgsnd() wymaga rozmiaru samej tresci BEZ pierwszego pola 'long mtype'
    size_t rozmiar_tresci = rozmiar_caly - sizeof(long);

    // Flaga 0 oznacza normalne czekanie bez zuzycia CPU, gdyby kolejka byla chwilowo pelna
    while (msgsnd(msgid, komunikat, rozmiar_tresci, 0) == -1) {
        if (errno == EINTR) {
            continue; // sygnal przerwal czekanie - ponawiamy wysylanie
        }
        ostrzezenie_systemowe("ipc: msgsnd");
        return -1;
    }
    return 0;
}

// Odbiera z kolejki wiadomosc o zadanym typie (np. -2 dla VIP/zwykly lub PID dla odpowiedzi).
// Jesli czekanie przerwie sygnal (EINTR, np. Ctrl+C), od razu wraca z kodem 1.
int msg_odbierz(int msgid, void *komunikat, size_t rozmiar_caly, long typ) {
    if (msgid == -1 || komunikat == NULL || rozmiar_caly <= sizeof(long)) {
        return -1;
    }

    // msgrcv() rowniez wymaga rozmiaru samej tresci BEZ pierwszego pola 'long mtype'
    size_t rozmiar_tresci = rozmiar_caly - sizeof(long);

    // Flaga 0 oznacza, ze proces grzecznie zasypia bez obciazania CPU, dopoki nie przyjdzie paczka
    if (msgrcv(msgid, komunikat, rozmiar_tresci, typ, 0) == -1) {
        if (errno == EINTR) {
            return 1; // przerwane sygnalem - proces moze sprawdzic flage konca i zakonczyc prace
        }
        if (errno != EIDRM && errno != EINVAL) {
            ostrzezenie_systemowe("ipc: msgrcv");
        }
        return -1;
    }
    return 0;
}

// Usuwa kolejke komunikatow z systemu Linux (IPC_RMID)
int msg_usun(int msgid) {
    if (msgid == -1) {
        return 0;
    }

    // msgctl() z IPC_RMID usuwa kolejke i budzi ewentualne czekajace procesy z bledem EIDRM
    if (msgctl(msgid, IPC_RMID, NULL) == -1) {
        ostrzezenie_systemowe("ipc: msgctl(IPC_RMID)");
        return -1;
    }
    return 0;
}
