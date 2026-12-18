// memcmp, memcpy, memmove, memset, bzero and the _chk versions, which run as
// 32-bit code (guest/rtfast.c) unless MAC32_HOSTCALLS=1: every length from 0
// to 70 at every alignment, larger sizes up to 8 KB, overlap both ways, and the
// sign of memcmp.
#include <string.h>
#include <strings.h>
extern void __bzero(void *, size_t);
extern void *__memcpy_chk(void *, const void *, size_t, size_t);
extern void *__memmove_chk(void *, const void *, size_t, size_t);
extern void *__memset_chk(void *, int, size_t, size_t);

static unsigned char a[160], b[160], c[160], big[3][9000];
static void fill(unsigned char *p, int n, int seed) { for (int i = 0; i < n; i++) p[i] = (unsigned char)(i * 7 + seed); }
static int same(const unsigned char *p, const unsigned char *q, int n) { for (int i = 0; i < n; i++) if (p[i] != q[i]) return 0; return 1; }

int main(void)
{
	for (int off = 0; off < 4; off++)
		for (int n = 0; n <= 70; n++) {
			fill(a, 160, 1); fill(b, 160, 1);
			if (memcmp(a + off, b + off, n)) return 1;
			if (n) {
				b[off + n - 1] ^= 0x80;			// last byte differs, high bit set
				int r = memcmp(a + off, b + off, n);
				if (a[off + n - 1] < b[off + n - 1] ? r >= 0 : r <= 0) return 2;
				if (memcmp(a + off, b + off, n - 1)) return 3;
			}
			fill(a, 160, 3); fill(c, 160, 9);
			if (memcpy(c + off, a + 1, n) != c + off || !same(c + off, a + 1, n)) return 4;
			if (n && c[off + n] != (unsigned char)((off + n) * 7 + 9)) return 5;	// nothing past the end
			if (memset(c + off, 0xab, n) != c + off) return 6;
			for (int i = 0; i < n; i++) if (c[off + i] != 0xab) return 7;
			bzero(c + off, n);
			for (int i = 0; i < n; i++) if (c[off + i]) return 8;
			memset(c, 1, sizeof c);
			__bzero(c + off, n);
			for (int i = 0; i < n; i++) if (c[off + i]) return 9;
		}
	// memmove with overlap, forward and backward
	for (int shift = 1; shift < 9; shift++) {
		fill(a, 160, 5); fill(b, 160, 5);
		memmove(a + shift, a, 100);
		if (!same(a + shift, b, 100)) return 10;
		fill(a, 160, 5);
		memmove(a, a + shift, 100);
		if (!same(a, b + shift, 100)) return 11;
	}
	// larger sizes: the 16-byte loops and their tails
	static const int sizes[] = { 255, 256, 257, 1023, 1024, 1025, 4100, 8191 };
	for (int i = 0; i < 8; i++) {
		int n = sizes[i];
		fill(big[0], 9000, 4); fill(big[1], 9000, 4);
		if (memcmp(big[0] + 3, big[1] + 3, n)) return 15;
		big[1][3 + n - 2] ^= 1;
		if (!memcmp(big[0] + 3, big[1] + 3, n) || memcmp(big[0] + 3, big[1] + 3, n - 2)) return 16;
		memcpy(big[2] + 1, big[0] + 5, n);
		if (!same(big[2] + 1, big[0] + 5, n)) return 17;
		fill(big[1], 9000, 4);
		memmove(big[0] + 7, big[0], n);				// overlap, destination above
		if (!same(big[0] + 7, big[1], n)) return 18;
		fill(big[0], 9000, 4);
		memmove(big[0], big[0] + 7, n);				// overlap, destination below
		if (!same(big[0], big[1] + 7, n)) return 19;
		memset(big[2], 0x5a, n);
		if (big[2][0] != 0x5a || big[2][n - 1] != 0x5a || big[2][n] == 0x5a) return 20;
	}
	// the checked versions with sizes that fit
	fill(a, 160, 2);
	if (__memcpy_chk(c, a, 50, sizeof c) != c || !same(c, a, 50)) return 12;
	if (__memmove_chk(c + 1, c, 50, sizeof c - 1) != c + 1 || !same(c + 1, a, 50)) return 13;
	if (__memset_chk(c, 0, 50, sizeof c) != c || c[0] || c[49]) return 14;
	return 0;
}
