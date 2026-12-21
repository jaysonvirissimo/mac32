// CFStringGetLength in 32-bit code (guest/rtfast.c) must always agree with the host's,
// whatever happened to the string: random edits, a freed string's address used again,
// other threads, and changes by calls that the engine does not know as edits.
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern void *objc_msgSend(void *, void *, ...);
extern void *sel_registerName(const char *);
extern void *NSClassFromString(CFStringRef);

static CFIndex (*host_length)(CFStringRef);	// from dlsym: always the host's
static int step;
#define CHECK(s) do { step++; CFIndex a_ = CFStringGetLength(s), b_ = host_length(s), c_ = CFStringGetLength(s); \
	if (a_ != b_ || c_ != b_) { printf("line %d, step %d: %ld %ld, host %ld\n", __LINE__, step, a_, c_, b_); return 1; } } while (0)
static int known(CFStringRef s) { return ((const unsigned *)s)[2] != 0; }	// its length is in the handle

static unsigned next(unsigned *seed, unsigned limit) { *seed = *seed * 1664525 + 1013904223; return (*seed >> 8) % limit; }

static int edits(unsigned seed, int rounds)
{
	const char *const words[] = { "", "a", "Data/", "  textures ", "stra\303\237e", "\303\211t\303\251.DDS", "\360\237\230\200", "0123456789012345678901234567890123456789" };
	CFMutableStringRef m = CFStringCreateMutable(NULL, 0);
	for (int i = 0; i < rounds; i++) {
		CFStringRef w = CFStringCreateWithCString(NULL, words[next(&seed, 8)], kCFStringEncodingUTF8);
		CFIndex n = host_length(m), at = n ? next(&seed, (unsigned)n) : 0;
		UniChar two[2] = { 'x', 0x416 };
		CHECK(w);
		switch (next(&seed, 17)) {
		case 0: case 1: CFStringAppend(m, w); break;
		case 2: CFStringAppendCString(m, "tail", kCFStringEncodingASCII); break;
		case 3: CFStringAppendCharacters(m, two, 2); break;
		case 4: CFStringInsert(m, at, w); break;
		case 5: CFStringDelete(m, CFRangeMake(at, (n - at) / 2)); break;
		case 6: CFStringReplace(m, CFRangeMake(at, (n - at) / 3), w); break;
		case 7: CFStringReplaceAll(m, w); break;
		case 8: CFStringFindAndReplace(m, CFSTR("a"), CFSTR("bcd"), CFRangeMake(0, n), 0); break;
		case 9: CFStringLowercase(m, NULL); break;
		case 10: CFStringUppercase(m, NULL); break;	// one letter can become two
		case 11: CFStringTrimWhitespace(m); break;
		case 12: CFStringTrim(m, CFSTR("a")); break;
		case 13: CFStringPad(m, CFSTR("."), 40, 0); break;
		case 14: CFStringNormalize(m, kCFStringNormalizationFormD); break;
		case 15: objc_msgSend(m, sel_registerName("appendString:"), w); break;	// not known as an edit
		case 16: CFStringFold(m, kCFCompareDiacriticInsensitive, NULL); break;	// nor this
		}
		CHECK(m);
		CFMutableStringRef copy = CFStringCreateMutableCopy(NULL, 0, m);
		CFStringRef fixed = CFStringCreateCopy(NULL, m);
		CHECK(copy); CHECK(fixed);
		if (!known(copy)) {	// (threads may share the host object behind `fixed`)
			 printf("a new copy has no known length\n"); return 1; }
		CFStringRef part = CFStringCreateWithSubstring(NULL, fixed, CFRangeMake(0, host_length(fixed) / 2));
		CHECK(part);
		CFStringAppend(copy, part);
		CHECK(copy);
		CFRelease(part); CFRelease(fixed); CFRelease(w);
		if (host_length(m) > 400 || next(&seed, 9) == 0) { CFRelease(m); m = copy; }	// known again
		else CFRelease(copy);
	}
	CFRelease(m);
	return 0;
}
static void *edits_on_thread(void *seed) { return (void *)(long)edits((unsigned)(long)seed, 1500); }

static CFMutableStringRef other;
static void release_edits(const void *info) { objc_msgSend(other, sel_registerName("appendString:"), CFSTR("late")); }

static void *allocate(CFIndex n, CFOptionFlags hint, void *info) { return malloc((size_t)n); }

int main(void)
{
	host_length = dlsym(RTLD_DEFAULT, "CFStringGetLength");
	if (!host_length) return 1;
	if (CFStringGetLength(CFSTR("constant")) != 8 || CFStringGetLength(CFSTR("")) != 0) return 2;

	// a freed string's address is used again, for a string of another length or kind
	for (int i = 0; i < 3000; i++) {
		char text[64];
		memset(text, 'a', sizeof text);
		text[20 + i % 40] = 0;
		CFStringRef s = CFStringCreateWithCString(NULL, text, kCFStringEncodingASCII);
		CHECK(s);
		CFRelease(s);
		CFMutableStringRef m = objc_msgSend(NSClassFromString(CFSTR("NSMutableString")), sel_registerName("alloc"));
		m = objc_msgSend(m, sel_registerName("initWithString:"), CFSTR("abc"));
		CHECK(m);
		objc_msgSend(m, sel_registerName("appendString:"), CFSTR("d"));
		CHECK(m);
		CFRelease(m);
	}

	if (edits(1, 3000)) return 3;
	pthread_t t[4];
	for (long i = 0; i < 4; i++) pthread_create(&t[i], NULL, edits_on_thread, (void *)(i + 2));
	for (int i = 0; i < 4; i++) { void *bad; pthread_join(t[i], &bad); if (bad) return 4; }

	// retained: still the same handle, with its length
	CFMutableStringRef m = CFStringCreateMutableCopy(NULL, 0, CFSTR("shared"));
	if (CFRetain(m) != m || !known(m)) return 5;
	CFRelease(m);
	// an object that holds the string changes it later, without a call that names it
	void *text = objc_msgSend(NSClassFromString(CFSTR("NSMutableAttributedString")), sel_registerName("alloc"));
	text = objc_msgSend(text, sel_registerName("initWithString:"), CFSTR("one"));
	CFMutableStringRef inside = objc_msgSend(text, sel_registerName("mutableString"));
	CHECK(inside);
	objc_msgSend(objc_msgSend(text, sel_registerName("mutableString")), sel_registerName("appendString:"), CFSTR(", more"));
	CHECK(inside);
	objc_msgSend(text, sel_registerName("setAttributedString:"), objc_msgSend(objc_msgSend(NSClassFromString(CFSTR("NSAttributedString")), sel_registerName("alloc")), sel_registerName("initWithString:"), CFSTR("another text")));
	CHECK(inside);
	// a buffer of the program's own
	UniChar buffer[8] = { 'a', 'b', 'c', 'd' };
	CFMutableStringRef outside = CFStringCreateMutableWithExternalCharactersNoCopy(NULL, buffer, 4, 8, kCFAllocatorNull);
	CHECK(outside);
	CFStringSetExternalCharactersNoCopy(outside, buffer, 2, 8);
	CHECK(outside);
	// the program's code runs inside CFRelease, and edits a string there
	other = m;
	CFAllocatorContext calls = { 0, "info", NULL, release_edits, NULL, allocate };
	CFAllocatorRef allocator = CFAllocatorCreate(NULL, &calls);
	if (!allocator) return 7;
	CHECK(m);
	CFRelease(allocator);
	CHECK(m);
	if (CFStringGetLength(m) != 10) return 6;
	return 0;
}
