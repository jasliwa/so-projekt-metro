/*
 * logger_klient.c - funkcje uzywane przez procesy do wysylania logow przez FIFO
 */

#include "common.h"
#include "logger.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

// Deskryptor otwartego potoku FIFO (prywatny dla danego procesu)
static int fd_fifo = -1; // -1 oznacza, ze potok nie jest jeszcze otwarty

// Otwiera potok FIFO do zapisu (z ponowieniem, jesli przerwie sygnal EINTR)
int logger_polacz(const char *sciezka_fifo) {
    if (sciezka_fifo == NULL) {
        return -1;
    }

    int fd = -1;
    while ((fd = open(sciezka_fifo, O_WRONLY)) == -1) { // O_WRONLY = otwieramy FIFO tylko do zapisu
        if (errno == EINTR) {
            continue; // jesli przerwano sygnalem, probujemy ponownie
        }
        ostrzezenie_systemowe("logger_polacz: open(FIFO)");
        return -1;
    }

    fd_fifo = fd; // zapamietujemy deskryptor dla funkcji logger_wyslij() i logger_rozlacz()
    return 0;
}

// Pakuje wiadomosc do struktury WiadomoscLog i wysyla ja przez write() do FIFO
int logger_wyslij(RolaProcesu rola, const char *format, ...) {
    if (fd_fifo == -1 || format == NULL) {
        return -1; // brak polaczenia z FIFO lub pusty tekst
    }

    WiadomoscLog paczka;
    memset(&paczka, 0, sizeof(paczka)); // zerujemy cala strukture (brak smieci z pamieci)
    paczka.rola = rola; // kto wysyla komunikat (np. ROLA_KASA)
    paczka.pid  = getpid(); // numer PID procesu wysylajacego

    // Odpakowujemy zmienne argumenty (...) i wpisujemy gotowy tekst do paczka.tresc
    va_list argumenty; // uchwyt na liste dodatkowych argumentow z (...)
    va_start(argumenty, format); // start czytania argumentow zaraz po 'format'
    vsnprintf(paczka.tresc, sizeof(paczka.tresc), format, argumenty); // skleja tekst jak printf
    va_end(argumenty); // sprzatamy po va_start

    // Wysylamy cala strukture (264 bajty) jednym write() do potoku FIFO
    ssize_t zapisano = -1; // ssize_t to rozmiar ze znakiem (moze przechowac -1 przy bledzie)
    while ((zapisano = write(fd_fifo, &paczka, sizeof(paczka))) == -1) {
        if (errno == EINTR) {
            continue; // jesli przerwal sygnal, probujemy wyslac ponownie
        }
        ostrzezenie_systemowe("logger_wyslij: write(FIFO)");
        return -1;
    }

    if (zapisano != (ssize_t)sizeof(paczka)) {
        return -1; // nie udalo sie wyslac calej paczki
    }
    return 0;
}

// Zamyka nasz koniec potoku FIFO
void logger_rozlacz(void) {
    if (fd_fifo != -1) { // zamykamy tylko, jesli potok jest faktycznie otwarty
        if (close(fd_fifo) == -1) { // zwalniamy deskryptor i sprawdzamy blad close()
            ostrzezenie_systemowe("logger_rozlacz: close(FIFO)");
        }
        fd_fifo = -1; // oznaczamy, ze potok jest juz zamkniety
    }
}
