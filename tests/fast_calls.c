// Host calls on the direct path (hostcall_dispatch, call_fast): integer, pointer and
// host object arguments in order, pointer results (NULL too), and int results.
#include <string.h>
#include <ctype.h>
#include <stdio.h>
extern int CGLChoosePixelFormat(const int *attributes, void **pixel_format, int *count);
extern int CGLCreateContext(void *pixel_format, void *share, void **context);
extern int CGLSetCurrentContext(void *context);
extern void *CGLGetCurrentContext(void);
extern int CGLLockContext(void *context);
extern int CGLUnlockContext(void *context);
enum { kCGLPFAAccelerated = 73 };

int main(void)
{
	char s[] = "abcabc";
	if (strchr(s, 'c') != s + 2 || strrchr(s, 'c') != s + 5) return 1;
	if (strchr(s, 'z') != NULL) return 2;
	unsigned char b[8] = { 1, 2, 0xf0, 4, 5, 6, 7, 8 };
	if (memchr(b, 0xf0, sizeof b) != b + 2 || memchr(b, 9, sizeof b) != NULL) return 3;
	if (memset(b, 0x7f, 3) != b || b[0] != 0x7f || b[2] != 0x7f || b[3] != 4) return 4;
	if (toupper('q') != 'Q' || toupper(EOF) != EOF) return 5;
	if (memcmp("abd", "abc", 3) <= 0 || memcmp("abc", "abd", 3) >= 0) return 6;

	const int attributes[] = { kCGLPFAAccelerated, 0 };
	void *format = 0, *context = 0;
	int count = 0;
	if (CGLChoosePixelFormat(attributes, &format, &count) || !format) return 7;
	if (CGLCreateContext(format, 0, &context) || !context) return 8;
	if (CGLSetCurrentContext(context) || CGLGetCurrentContext() != context) return 9;
	// the context lock is recursive
	if (CGLLockContext(context) || CGLLockContext(context)) return 10;
	if (CGLUnlockContext(context) || CGLUnlockContext(context)) return 11;
	if (CGLSetCurrentContext(0) || CGLGetCurrentContext() != 0) return 12;
	return 0;
}
