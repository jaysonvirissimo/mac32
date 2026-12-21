// qsort and bsearch. Equal elements must come out in the same order as from the
// system's qsort: the numbers in `expected` are from it. Built as a normal Mac
// program, this file prints them:
//   clang -DPRINT -o /tmp/sort_order tests/sort_order.c && /tmp/sort_order
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static unsigned seed;
static unsigned next(unsigned limit) { seed = seed * 1664525 + 1013904223; return (seed >> 8) % limit; }

static int unaligned, nested;
static int by_key(const void *a, const void *b)
{
	unsigned x, y;
	memcpy(&x, a, 4); memcpy(&y, b, 4);
	__attribute__((aligned(16))) volatile char here[16];
	here[0] = 0;
	if ((unsigned long)here & 15) unaligned = 1;
	return x < y ? -1 : x > y;
}
static int by_key_sorting(const void *a, const void *b)	// a comparator that sorts
{
	unsigned v[9][2];
	for (int i = 0; i < 9; i++) { v[i][0] = (unsigned)(9 - i); v[i][1] = 0; }
	qsort(v, 9, sizeof v[0], by_key);
	for (int i = 0; i < 9; i++) if (v[i][0] != (unsigned)i + 1) nested = 1;
	return by_key(a, b);
}

enum { KINDS = 7, SIZES = 8 };
static const unsigned sizes[SIZES] = { 0, 1, 2, 7, 8, 41, 1000, 5000 };
static const unsigned widths[3] = { 8, 11, 36 };	// words, odd bytes, a larger struct

// a hash of the sorted elements: the key and where each was before
static unsigned run(unsigned n, unsigned width, int kind, int (*cmp)(const void *, const void *))
{
	unsigned char *a = malloc(n * width + 16);
	memset(a, 0xee, n * width + 16);
	for (unsigned i = 0; i < n; i++) {
		unsigned key = kind == 0 ? next(1u << 24) : kind == 1 ? next(3) : kind == 2 ? next(50) : kind == 3 ? i
			     : kind == 4 ? n - i : kind == 5 ? (i < n / 2 ? i : n - i) : next(20) ? i : next(n);
		memset(a + i * width, (int)(i * 7), width);
		memcpy(a + i * width, &key, 4);
		memcpy(a + i * width + 4, &i, 4);
	}
	qsort(a, n, width, cmp);
	unsigned h = 2166136261u;
	for (unsigned i = 0; i < n * width + 16; i++) h = (h ^ a[i]) * 16777619;	// the 16 bytes after it too
	for (unsigned i = 1; i < n; i++) if (by_key(a + (i - 1) * width, a + i * width) > 0) h = 0;
	free(a);
	return h;
}

static unsigned all(unsigned width, int kind)
{
	unsigned h = 0;
	seed = 1;
	for (int s = 0; s < SIZES; s++) h = h * 31 + run(sizes[s], width, kind, by_key);
	return h;
}

#ifdef PRINT
int main(void)
{
	for (int w = 0; w < 3; w++) {
		printf("\t{ ");
		for (int k = 0; k < KINDS; k++) printf("0x%08x, ", all(widths[w], k));
		printf("},\n");
	}
	return 0;
}
#else
static const unsigned expected[3][KINDS] = {
	{ 0x466dfbef, 0x138dbf3b, 0x292f4269, 0xcba87660, 0x92168a09, 0x458bca5a, 0x34f1d5dd, },
	{ 0xe58f098d, 0xe23c3cb1, 0xc898f43d, 0x6b3da3b6, 0x6cd2606b, 0xbf3bb446, 0xd924a455, },
	{ 0x2332977f, 0x83f1d743, 0xeb262629, 0x2f525270, 0xaffbda61, 0x12190232, 0x53754795, },
};

int main(void)
{
	int bad = 0;
	for (int w = 0; w < 3; w++)
		for (int k = 0; k < KINDS; k++)
			if (all(widths[w], k) != expected[w][k]) { printf("width %u, kind %d: other order\n", widths[w], k); bad = 1; }
	if (bad) return 1;
	if (unaligned) return 2;
	seed = 5;
	unsigned plain = run(300, 8, 2, by_key);
	seed = 5;
	if (run(300, 8, 2, by_key_sorting) != plain || nested) return 3;

	unsigned v[101][2];
	for (unsigned i = 0; i < 101; i++) { v[i][0] = 2 * i; v[i][1] = i; }
	for (unsigned n = 0; n <= 101; n++)
		for (unsigned key = 0; key < 204; key++) {
			unsigned *found = bsearch(&key, v, n, sizeof v[0], by_key);
			unsigned *want = !(key & 1) && key / 2 < n ? v[key / 2] : NULL;
			if (found != want) return 4;
		}
	return 0;
}
#endif
