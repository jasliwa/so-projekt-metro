# Makefile - automatyczna kompilacja projektu Metro (Temat 11)

CC     = gcc
CFLAGS = -std=c11 -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L \
         -Wall -Wextra -Werror -pedantic -g -pthread -Iinclude

# Informuje make, ze 'all' i 'clean' to polecenia, a nie nazwy plikow
.PHONY: all clean

# Domyslny cel - uruchamia sie, gdy wpiszesz samo: make
all: bin/main

# Budowanie programu glownego: jesli zmieni sie ktorys z plikow po dwukropku,
# make tworzy foldery bin/ i logs/ oraz kompiluje program przez gcc
bin/main: src/main.c src/utils.c include/common.h include/config.h
	mkdir -p bin logs
	$(CC) $(CFLAGS) src/main.c src/utils.c -o bin/main

# Czyszczenie plikow wynikowych - uruchamia sie po wpisaniu: make clean
clean:
	rm -rf bin logs/*.log
