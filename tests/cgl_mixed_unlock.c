// A context locked twice with CGLLockContext, then unlocked once by a way that
// guest/rtfast.c does not count (-[NSOpenGLContext unlock], also through
// performSelector:, and CGLUnlockContext from dlsym): it is still held, and
// another thread gets it only after the last unlock. PipeKnight found the fault.
#include <pthread.h>
#include <unistd.h>
#include <dlfcn.h>

extern int CGLLockContext(void *), CGLUnlockContext(void *), CGLDestroyContext(void *);
extern const void *CFStringCreateWithCString(const void *, const char *, unsigned);
extern void *NSClassFromString(const void *), *sel_registerName(const char *);
extern void *objc_msgSend(void *, void *, ...);
#define SEL(s) sel_registerName(s)
static void *new_object(const char *cls) { return objc_msgSend(NSClassFromString(CFStringCreateWithCString(0, cls, 0x08000100)), SEL("alloc")); }

static int got;
static pthread_t t;
static void *taker(void *context)
{
	if (CGLLockContext(context)) return (void *)1;
	__atomic_store_n(&got, 1, __ATOMIC_SEQ_CST);
	return (void *)(long)CGLUnlockContext(context);
}
static int start(void *context) { got = 0; return pthread_create(&t, 0, taker, context); }
static int has(void) { usleep(30000); return __atomic_load_n(&got, __ATOMIC_SEQ_CST); }
static int finish(void) { void *r; return pthread_join(t, &r) || r || !got; }

enum { APPKIT, PERFORM, DYNAMIC, WAYS };
static void *ns;
static int (*dynamic_unlock)(void *);
static int other_unlock(int way, void *c)
{
	if (way == APPKIT) objc_msgSend(ns, SEL("unlock"));
	if (way == PERFORM) objc_msgSend(ns, SEL("performSelector:"), SEL("unlock"));
	return way == DYNAMIC ? dynamic_unlock(c) : 0;
}

int main(void)
{
	static const unsigned want[] = { 73, 0 };
	void *f = objc_msgSend(new_object("NSOpenGLPixelFormat"), SEL("initWithAttributes:"), want);
	ns = f ? objc_msgSend(new_object("NSOpenGLContext"), SEL("initWithFormat:shareContext:"), f, (void *)0) : 0;
	void *c = ns ? objc_msgSend(ns, SEL("CGLContextObj")) : 0;
	dynamic_unlock = (int (*)(void *))dlsym(RTLD_DEFAULT, "CGLUnlockContext");
	if (!c || !dynamic_unlock) return 1;

	for (int way = 0; way < WAYS; way++) {
		// the other unlock first, then the counted ones
		if (CGLLockContext(c) || CGLLockContext(c) || CGLLockContext(c)) return 10 + way;
		if (other_unlock(way, c) || start(c) || has()) return 20 + way;
		if (CGLUnlockContext(c) || has()) return 30 + way;
		if (CGLUnlockContext(c) || finish()) return 40 + way;

		// a nested lock after it is still counted right
		if (CGLLockContext(c) || CGLLockContext(c) || other_unlock(way, c) || CGLLockContext(c)) return 50 + way;
		if (CGLUnlockContext(c) || start(c) || has()) return 60 + way;
		if (other_unlock(way, c) || finish()) return 70 + way;
	}

	// AppKit's lock, let go by CGL, and the reverse
	objc_msgSend(ns, SEL("lock"));
	if (CGLLockContext(c) || CGLUnlockContext(c) || start(c) || has()) return 80;
	if (CGLUnlockContext(c) || finish()) return 81;
	if (CGLLockContext(c) || CGLLockContext(c)) return 82;
	objc_msgSend(ns, SEL("lock"));
	if (CGLUnlockContext(c) || CGLUnlockContext(c) || start(c) || has()) return 83;
	objc_msgSend(ns, SEL("unlock"));
	return finish() ? 84 : 0;
}
