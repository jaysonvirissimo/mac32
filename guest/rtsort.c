// qsort and bsearch in guest code. The comparator is 32-bit code: a sort on the
// host pays two mode switches for each comparison. Bound like the functions in
// rtfast.c (guest_preferred in src/macho.c); MAC32_HOST_SORT=1 keeps the host's.
//
// The order of elements that compare equal is not defined, but a program may
// have come to depend on it. So this makes the same choices as the system's
// qsort: Bentley and McIlroy, "Engineering a Sort Function" (1993), with the
// system's cutoffs, its insertion sort for input that is nearly in order, and a
// heapsort when the recursion gets too deep. tests/sort_order.c compares the two.

typedef unsigned long size_t;
typedef unsigned char u8;
typedef unsigned __attribute__((may_alias, aligned(1))) word;
typedef int (*compare)(const void *, const void *);

static inline void swap(u8 *a, u8 *b, size_t n)
{
	for (; n >= 4; a += 4, b += 4, n -= 4) { word t = *(word *)a; *(word *)a = *(word *)b; *(word *)b = t; }
	for (; n; a++, b++, n--) { u8 t = *a; *a = *b; *b = t; }
}

static inline u8 *median(u8 *a, u8 *b, u8 *c, compare cmp)
{
	if (cmp(a, b) < 0) return cmp(b, c) < 0 ? b : cmp(a, c) < 0 ? c : a;
	return cmp(b, c) > 0 ? b : cmp(a, c) < 0 ? a : c;
}

// 0 if it gave up after more than `limit` swaps
static int insertion(u8 *a, size_t n, size_t size, compare cmp, size_t limit)
{
	size_t swaps = 0;
	for (u8 *m = a + size; m < a + n * size; m += size)
		for (u8 *l = m; l > a && cmp(l - size, l) > 0; l -= size) {
			swap(l, l - size, size);
			if (++swaps > limit) return 0;
		}
	return 1;
}

static void sift(u8 *a, size_t root, size_t n, size_t size, compare cmp)
{
	for (size_t child; (child = 2 * root + 1) < n; root = child) {
		if (child + 1 < n && cmp(a + child * size, a + (child + 1) * size) < 0) child++;
		if (cmp(a + root * size, a + child * size) >= 0) return;
		swap(a + root * size, a + child * size, size);
	}
}

static void heap(u8 *a, size_t n, size_t size, compare cmp)
{
	for (size_t i = n / 2; i-- > 0;) sift(a, i, n, size, cmp);
	while (n-- > 1) { swap(a, a + n * size, size); sift(a, 0, n, size, cmp); }
}

static void sort(u8 *a, size_t n, size_t size, compare cmp, int depth)
{
	for (;;) {
		if (depth-- <= 0) { heap(a, n, size, cmp); return; }
		if (n <= 7) { insertion(a, n, size, cmp, ~0ul); return; }
		u8 *end = a + n * size, *mid = a + n / 2 * size;
		u8 *lo = a, *hi = end - size;
		if (n > 40) {
			size_t d = n / 8 * size;
			lo = median(lo, lo + d, lo + 2 * d, cmp);
			mid = median(mid - d, mid, mid + d, cmp);
			hi = median(hi - 2 * d, hi - d, hi, cmp);
		}
		mid = median(lo, mid, hi, cmp);
		swap(a, mid, size);

		// equal | less | not seen | greater | equal, with the pivot at a
		u8 *eq_lo = a + size, *b = eq_lo, *c = end - size, *eq_hi = c;
		int moved = 0, r;
		for (;;) {
			for (; b <= c && (r = cmp(b, a)) <= 0; b += size)
				if (r == 0) { moved = 1; swap(eq_lo, b, size); eq_lo += size; }
			for (; b <= c && (r = cmp(c, a)) >= 0; c -= size)
				if (r == 0) { moved = 1; swap(c, eq_hi, size); eq_hi -= size; }
			if (b > c) break;
			swap(b, c, size);
			moved = 1;
			b += size;
			c -= size;
		}

		size_t less = (size_t)(b - eq_lo), greater = (size_t)(eq_hi - c);
		size_t k = (size_t)(eq_lo - a) < less ? (size_t)(eq_lo - a) : less;
		swap(a, b - k, k);
		k = (size_t)(end - eq_hi) - size;
		if (greater < k) k = greater;
		swap(b, end - k, k);
		if (!moved && insertion(a, n, size, cmp, 1 + n / 4)) return;	// nothing moved: it may be in order already

		// the smaller part by recursion, so the stack stays short
		if (less <= greater) {
			if (less > size) sort(a, less / size, size, cmp, depth);
			if (greater <= size) return;
			a = end - greater;
			n = greater / size;
		} else {
			if (greater > size) sort(end - greater, greater / size, size, cmp, depth);
			n = less / size;
		}
	}
}

void mac32_guest_qsort(void *base, size_t n, size_t size, compare cmp)
{
	if (n < 2 || !size) return;
	sort(base, n, size, cmp, 2 * (31 - __builtin_clz((unsigned)n)));
}

void *mac32_guest_bsearch(const void *key, const void *base, size_t n, size_t size, compare cmp)
{
	const u8 *a = base;
	for (; n; n >>= 1) {
		const u8 *p = a + (n >> 1) * size;
		int r = cmp(key, p);
		if (!r) return (void *)p;
		if (r > 0) { a = p + size; n--; }
	}
	return 0;
}
