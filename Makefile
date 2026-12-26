CC ?= gcc
CFLAGS ?= -O3 -march=native -Wall -Wextra -pthread

hyperemu: hyperemu.c
	$(CC) $(CFLAGS) -o hyperemu hyperemu.c

guests: hyperemu
	for g in hello fib multicore disco dispositivos bench app_hello gpu; do \
		python3 montador.py guests/$$g.o64asm guests/$$g.bin; \
	done

teste: guests
	python3 testes.py

bench: guests
	./hyperemu bench guests/bench.bin

limpar:
	rm -f hyperemu hyperemu-disco.img framebuffer.ppm
