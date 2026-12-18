// CGLLockContext taken again by the thread that holds it, which runs as 32-bit
// code (guest/rtfast.c) unless MAC32_HOSTCALLS=1 or MAC32_HOST_LOCKS=1: another
// thread gets the lock only after the last unlock, two contexts can be held at
// once, and -[NSOpenGLContext lock] inside is still the same lock.
#include <pthread.h>
#include <unistd.h>

extern int CGLChoosePixelFormat(const int *, void **, int *);
extern int CGLCreateContext(void *, void *, void **);
extern int CGLLockContext(void *), CGLUnlockContext(void *);
extern int mac32_host_CGLLockContext(void *), mac32_host_CGLUnlockContext(void *);
extern const void *CFStringCreateWithCString(const void *, const char *, unsigned);
extern void *NSClassFromString(const void *), *sel_registerName(const char *);
extern void *objc_msgSend(void *, void *, ...);
#define SEL(s) sel_registerName(s)
static void *new_object(const char *cls) { return objc_msgSend(NSClassFromString(CFStringCreateWithCString(0, cls, 0x08000100)), SEL("alloc")); }

static int got;
static void *taker(void *context)
{
	if (CGLLockContext(context)) return (void *)1;
	__atomic_store_n(&got, 1, __ATOMIC_SEQ_CST);
	return (void *)(long)CGLUnlockContext(context);
}
static int has(void) { usleep(30000); return __atomic_load_n(&got, __ATOMIC_SEQ_CST); }
static pthread_t t;
static int start(void *context) { got = 0; return pthread_create(&t, 0, taker, context); }
static int finish(void) { void *r; return pthread_join(t, &r) || r || !got; }

// four threads add to one plain counter under nested locks
static int counter;
static void *adder(void *context)
{
	for (int i = 0; i < 20000; i++) {
		int depth = 1 + i % 4;
		for (int k = 0; k < depth; k++) if (CGLLockContext(context)) return (void *)1;
		int c = counter;
		for (volatile int k = 0; k < 5; k++) ;
		counter = c + 1;
		for (int k = 0; k < depth; k++) if (CGLUnlockContext(context)) return (void *)1;
	}
	return 0;
}

int main(void)
{
	const int attributes[] = { 73, 0 };
	void *format = 0, *a = 0, *b = 0;
	int count = 0;
	if (CGLChoosePixelFormat(attributes, &format, &count) || !format) return 1;
	if (CGLCreateContext(format, 0, &a) || CGLCreateContext(format, 0, &b) || !a || !b) return 2;

	// nested: held until the last unlock
	for (int i = 0; i < 3; i++) if (CGLLockContext(a)) return 3;
	if (start(a) || has()) return 4;
	if (CGLUnlockContext(a) || CGLUnlockContext(a) || has()) return 5;
	if (CGLUnlockContext(a) || finish()) return 6;

	// two contexts, let go in either order
	for (int order = 0; order < 2; order++) {
		void *first = order ? a : b, *last = order ? b : a;
		if (CGLLockContext(a) || CGLLockContext(b) || CGLLockContext(a) || CGLLockContext(b)) return 7;
		if (CGLUnlockContext(first) || start(first) || has()) return 8;
		if (CGLUnlockContext(first) || finish()) return 9;
		if (start(last) || has()) return 10;
		if (CGLUnlockContext(last) || has() || CGLUnlockContext(last) || finish()) return 11;
	}

	// an unlock without a lock gives what the host gives, and breaks nothing
	if (CGLUnlockContext(a) != mac32_host_CGLUnlockContext(a)) return 12;
	if (CGLLockContext(a) || start(a) || has() || CGLUnlockContext(a) || finish()) return 13;

	// no context
	if (CGLLockContext(0) != mac32_host_CGLLockContext(0)) return 14;

	// AppKit's lock inside ours
	static const unsigned want[] = { 73, 0 };
	void *f = objc_msgSend(new_object("NSOpenGLPixelFormat"), SEL("initWithAttributes:"), want);
	void *ns = f ? objc_msgSend(new_object("NSOpenGLContext"), SEL("initWithFormat:shareContext:"), f, (void *)0) : 0;
	void *c = ns ? objc_msgSend(ns, SEL("CGLContextObj")) : 0;
	if (!c) return 15;
	if (CGLLockContext(c) || CGLLockContext(c)) return 16;
	objc_msgSend(ns, SEL("lock"));
	objc_msgSend(ns, SEL("unlock"));
	if (start(c) || has()) return 17;
	if (CGLUnlockContext(c) || has() || CGLUnlockContext(c) || finish()) return 18;

	pthread_t th[4];
	for (int i = 0; i < 4; i++) if (pthread_create(&th[i], 0, adder, a)) return 19;
	for (int i = 0; i < 4; i++) { void *r; if (pthread_join(th[i], &r) || r) return 20; }
	return counter == 80000 ? 0 : 21;
}
