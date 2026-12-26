CFLAGS=-O3 -march=native -Wall -Wextra -Wno-misleading-indentation
all: baobab bench/bureau study/codecs
baobab: src/baobab.c
	$(CC) $(CFLAGS) $< -o $@ -llz4 -lm
bench/bureau: bench/bureau.c
	$(CC) $(CFLAGS) $< -o $@ -lm -lpthread
study/codecs: study/codecs.c
	$(CC) $(CFLAGS) $< -o $@ -llz4 -lzstd -lm
clean:
	rm -f baobab bench/bureau study/codecs
