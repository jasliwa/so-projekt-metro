/*
 * ipc.c - implementacja mechanizmow IPC System V (pamiec dzielona SHM)
 */

#include "ipc.h"

#include <errno.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>

// Generuje unikalny klucz IPC na podstawie katalogu projektu (".") i pojedynczego znaku
key_t utworz_klucz_ipc(char id_projektu) {
    // ftok() laczy numer i-wezla katalogu "." z literka (np. 'M', 'S', 'K') w klucz key_t
    key_t klucz = ftok(SCIEZKA_KLUCZA_IPC, (int)id_projektu);
    if (klucz == (key_t)-1) { // (key_t)-1 oznacza blad funkcji ftok()
        ostrzezenie_systemowe("ipc: ftok");
        return (key_t)-1;
    }
    return klucz;  // zwracamy gotowy klucz do uzycia w shmget / semget / msgget
}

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

    // shmat() podpina segment pod nasz adres pamieci; blad to (void *)-1, nie NULL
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
    *out_stan = stan;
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
    *out_stan = (StanStacji *)adres;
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
