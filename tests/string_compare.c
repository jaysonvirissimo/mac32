// CFStringCompareWithOptions in 32-bit code (guest/rtfast.c) must always agree with the
// host's: every pair of ASCII characters, random strings and ranges, strings that are not
// ASCII, other options, edited strings, a freed string's address used again, and threads.
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern void *objc_msgSend(void *, void *, ...);
extern void *sel_registerName(const char *);

typedef CFComparisonResult (*compare)(CFStringRef, CFStringRef, CFRange, CFStringCompareFlags);
static compare host;	// from dlsym: always the host's
static unsigned text(CFStringRef s) { return ((const unsigned *)s)[4]; }	// its characters, for 32-bit code

// the first call may go to the host and keep the characters, the second can use them
static int differs(int line, CFStringRef a, CFStringRef b, CFRange r, CFStringCompareFlags f)
{
	int want = (int)host(a, b, r, f), one = (int)CFStringCompareWithOptions(a, b, r, f), two = (int)CFStringCompareWithOptions(a, b, r, f);
	if (one == want && two == want) return 0;
	char x[256] = "?", y[256] = "?";
	CFStringGetCString(a, x, sizeof x, kCFStringEncodingUTF8);
	CFStringGetCString(b, y, sizeof y, kCFStringEncodingUTF8);
	printf("line %d: \"%s\" %ld+%ld \"%s\" options %lu: %d %d, host %d\n", line, x, r.location, r.length, y, (unsigned long)f, one, two, want);
	return 1;
}
#define CHECK(a, b, r, f) do { if (differs(__LINE__, a, b, r, f)) return 1; } while (0)
#define ALL(s) CFRangeMake(0, CFStringGetLength(s))

static unsigned next(unsigned *seed, unsigned limit) { *seed = *seed * 1664525 + 1013904223; return (*seed >> 8) % limit; }

static int every_pair(void)
{
	static CFStringRef one[128], inside[128];
	for (int c = 0; c < 128; c++) {
		UniChar u[3] = { 'm', (UniChar)c, 'M' };
		one[c] = CFStringCreateWithCharacters(NULL, u + 1, 1);
		inside[c] = CFStringCreateWithCharacters(NULL, u, 3);
	}
	for (int c = 0; c < 128; c++)
		for (int d = 0; d < 128; d++)
			for (CFStringCompareFlags f = 0; f < 2; f++) {
				CHECK(one[c], one[d], CFRangeMake(0, 1), f);
				CHECK(inside[c], inside[d], CFRangeMake(0, 3), f);
				CHECK(inside[c], one[d], CFRangeMake(1, 1), f);
			}
	if (CFStringCompareWithOptions != host)	// MAC32_HOST_STRINGS=1 is off
		for (int c = 0; c < 128; c++) if (text(one[c]) <= 1 || text(inside[c]) <= 1) { printf("character %d is not kept\n", c); return 1; }
	return 0;
}

static CFStringRef random_string(unsigned *seed)
{
	static const char *const words[] = { "", "a", "A", "_", "[", "Data/", "data/", "textures\\", "TEXTURES\\", "0", "10", "9", "-", " ", ".dds", ".DDS",
		"stra\303\237e", "\303\251", "e\314\201", "\303\211", "\360\237\230\200", "\314\201", "\302\255" };
	char buffer[256] = "";
	unsigned ascii = next(seed, 4), n = next(seed, 6);
	for (unsigned i = 0; i < n; i++) {
		const char *w = words[next(seed, ascii ? 16 : 23)];
		memcpy(buffer + strlen(buffer), w, strlen(w) + 1);	// at most 5 of 10 bytes
	}
	return CFStringCreateWithCString(NULL, buffer, kCFStringEncodingUTF8);
}

static int random_strings(unsigned seed, int rounds)
{
	enum { N = 24 };
	for (int k = 0; k < rounds; k++) {
		CFStringRef s[N];
		for (int i = 0; i < N; i++) s[i] = random_string(&seed);
		for (int i = 0; i < 200; i++) {
			CFStringRef a = s[next(&seed, N)], b = s[next(&seed, N)];
			CFIndex n = CFStringGetLength(a), at = next(&seed, (unsigned)n + 1);
			static const CFStringCompareFlags other[] = { 16, 17, 64, 65, 128, 129, 256, 257, 512, 513 };
			CHECK(a, b, ALL(a), next(&seed, 2));
			CHECK(a, b, CFRangeMake(at, next(&seed, (unsigned)(n - at) + 1)), next(&seed, 2));
			CHECK(a, b, ALL(a), other[next(&seed, 10)]);
		}
		for (int i = 0; i < N; i++) CFRelease(s[i]);	// the next round uses the addresses again
	}
	return 0;
}

static CFStringRef shared[64];
static void *on_thread(void *p)
{
	unsigned seed = (unsigned)(long)p;
	if (random_strings(seed, 60)) return (void *)1;
	for (int i = 0; i < 30000; i++) {	// strings that all threads compare, copy and retain
		int x = (int)next(&seed, 64), y = (int)next(&seed, 64);
		CFStringRef copy = CFStringCreateCopy(NULL, shared[x]);
		int got = (int)CFStringCompareWithOptions(copy, shared[y], CFRangeMake(0, 6), 0);
		CFRelease(copy);
		if (got != (x < y ? -1 : x > y)) { printf("thread: %d, %d gave %d\n", x, y, got); return (void *)2; }
	}
	return NULL;
}

static int edits(unsigned seed)
{
	CFMutableStringRef m = CFStringCreateMutableCopy(NULL, 0, CFSTR("start"));
	for (int i = 0; i < 4000; i++) {
		CFStringRef w = random_string(&seed);
		CHECK(m, w, ALL(m), 1);
		CFIndex n = CFStringGetLength(m);
		switch (next(&seed, 7)) {
		case 0: CFStringAppend(m, w); break;
		case 1: CFStringReplaceAll(m, w); break;
		case 2: CFStringLowercase(m, NULL); break;	// the same length
		case 3: CFStringUppercase(m, NULL); break;
		case 4: if (n) CFStringReplace(m, CFRangeMake(next(&seed, (unsigned)n), 1), CFSTR("q")); break;	// the same length
		case 5: if (n) objc_msgSend(m, sel_registerName("replaceCharactersInRange:withString:"), CFRangeMake(0, 1), CFSTR("z")); break;	// not known as an edit
		case 6: CFStringReplaceAll(m, CFSTR("Data/Textures")); break;
		}
		CHECK(m, w, ALL(m), 0);
		CHECK(w, m, ALL(w), 1);
		CHECK(m, CFSTR("data/textures"), ALL(m), 1);
		CFRelease(w);
		if (CFStringGetLength(m) > 150 || i % 9 == 0) {
			CFMutableStringRef c = CFStringCreateMutableCopy(NULL, 0, m);
			CFRelease(m);
			m = c;
		}
	}
	CFRelease(m);
	return 0;
}

static double each(compare f, CFStringRef a, CFStringRef b, CFStringCompareFlags o)
{
	mach_timebase_info_data_t t;
	mach_timebase_info(&t);
	uint64_t start = mach_absolute_time();
	for (int i = 0; i < 200000; i++) f(a, b, CFRangeMake(0, 34), o);
	return (double)(mach_absolute_time() - start) * t.numer / t.denom / 200000;
}

int main(void)
{
	host = (compare)dlsym(RTLD_DEFAULT, "CFStringCompareWithOptions");
	if (!host) return 1;
	if (every_pair()) return 2;
	CHECK(CFSTR("Constant"), CFSTR("constant"), CFRangeMake(0, 8), 0);
	CHECK(CFSTR("Constant"), CFSTR("constant"), CFRangeMake(0, 8), 1);
	CHECK(CFSTR(""), CFSTR(""), CFRangeMake(0, 0), 0);
	if (random_strings(1, 300)) return 3;
	if (edits(7)) return 4;

	// longer than the engine keeps, and just as long
	char big[1100];
	memset(big, 'x', sizeof big);
	for (int n = 1022; n < 1028; n++) {
		CFStringRef a = CFStringCreateWithBytes(NULL, (const UInt8 *)big, n, kCFStringEncodingASCII, 0), b = CFStringCreateWithBytes(NULL, (const UInt8 *)big, n - 1, kCFStringEncodingASCII, 0);
		CHECK(a, b, ALL(a), 0); CHECK(b, a, ALL(b), 1); CHECK(a, b, CFRangeMake(1, n - 1), 1);
		CFRelease(a); CFRelease(b);
	}

	for (int i = 0; i < 64; i++) {
		char name[8];
		snprintf(name, sizeof name, "name%02d", i);
		shared[i] = CFStringCreateWithCString(NULL, name, kCFStringEncodingASCII);
	}
	pthread_t t[4];
	for (long i = 0; i < 4; i++) pthread_create(&t[i], NULL, on_thread, (void *)(i + 2));
	int failed = 0;
	for (int i = 0; i < 4; i++) { void *bad; pthread_join(t[i], &bad); if (bad) failed = 1; }
	if (failed) return 5;

	CFStringRef a = CFStringCreateWithCString(NULL, "Data/Textures/Detroit/street01.dds", kCFStringEncodingASCII);
	CFStringRef b = CFStringCreateWithCString(NULL, "data/textures/detroit/street02.dds", kCFStringEncodingASCII);
	CHECK(a, b, ALL(a), 1);
	for (int o = 0; o < 2; o++) printf("options %d: %.0f ns, host %.0f ns\n", o, each(CFStringCompareWithOptions, a, b, o), each(host, a, b, o));
	return 0;
}
