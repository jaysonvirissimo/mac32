// A thread disposes of an OpenGL context that it has locked twice, and the next
// context gets the same address. The old locks must not count for the new one: when
// that thread locks it, other threads wait. For contexts made by CGL, by
// NSOpenGLContext and by NSOpenGLView.
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

extern int CGLChoosePixelFormat(const int *, void **, int *);
extern int CGLCreateContext(void *, void *, void **), CGLDestroyContext(void *);
extern int CGLLockContext(void *), CGLUnlockContext(void *);
extern const void *CFStringCreateWithCString(const void *, const char *, unsigned);
extern void *NSClassFromString(const void *), *sel_registerName(const char *);
extern void *objc_msgSend(void *, void *, ...);
#define SEL(s) sel_registerName(s)
static void *new_object(const char *cls) { return objc_msgSend(NSClassFromString(CFStringCreateWithCString(0, cls, 0x08000100)), SEL("alloc")); }

static void *ns, *context;
static int got, step, bad;
static void set_step(int s) { __atomic_store_n(&step, s, __ATOMIC_SEQ_CST); }
static void wait_step(int s) { while (__atomic_load_n(&step, __ATOMIC_SEQ_CST) != s) usleep(200); }

// the disposing thread: 1 lock once, 3 unlock, then lock twice and dispose
static void *worker(void *unused)
{
	for (;;) {
		wait_step(1);
		if (!context) return 0;
		bad |= CGLLockContext(context);
		set_step(2);
		wait_step(3);
		bad |= CGLUnlockContext(context);
		set_step(4);
		wait_step(5);
		bad |= CGLLockContext(context) | CGLLockContext(context);
		if (ns) objc_msgSend(ns, SEL("release"));
		else bad |= CGLDestroyContext(context);
		set_step(6);
	}
}
static void *taker(void *c)
{
	if (CGLLockContext(c)) return (void *)1;
	__atomic_store_n(&got, 1, __ATOMIC_SEQ_CST);
	return (void *)(long)CGLUnlockContext(c);
}

enum { CGL, CONTEXT, VIEW, KINDS, ROUNDS = 24 };
int main(void)
{
	static const int want[] = { 73, 0 };
	static const char *const names[] = { "CGL", "NSOpenGLContext", "NSOpenGLView" };
	struct { float x, y, w, h; } frame = { 0, 0, 32, 32 };
	void *raw = 0, *r;
	int count = 0, result = 0;
	if (CGLChoosePixelFormat(want, &raw, &count) || !raw) return 1;
	void *format = objc_msgSend(new_object("NSOpenGLPixelFormat"), SEL("initWithAttributes:"), want);
	pthread_t w, t;
	if (!format) return 2;
	for (int kind = 0; kind < KINDS; kind++) {
		// a new worker for each kind: an old one can keep a lock record of its last context
		void *seen[ROUNDS];
		int again = 0, shared = 0;
		step = 0;
		if (pthread_create(&w, 0, worker, 0)) return 3;
		for (int i = 0; i < ROUNDS; i++) {
			void *pool = objc_msgSend(new_object("NSAutoreleasePool"), SEL("init"));
			ns = context = 0;
			if (kind == CGL) {
				if (CGLCreateContext(raw, 0, &context)) return 4;
			} else if (kind == CONTEXT) {
				ns = objc_msgSend(new_object("NSOpenGLContext"), SEL("initWithFormat:shareContext:"), format, (void *)0);
			} else {
				void *view = objc_msgSend(new_object("NSOpenGLView"), SEL("initWithFrame:pixelFormat:"), frame, format);
				ns = objc_msgSend(objc_msgSend(view, SEL("openGLContext")), SEL("retain"));
				context = objc_msgSend(ns, SEL("CGLContextObj"));
				objc_msgSend(view, SEL("clearGLContext"));
				objc_msgSend(view, SEL("release"));
			}
			if (kind == CONTEXT) context = objc_msgSend(ns, SEL("CGLContextObj"));
			objc_msgSend(pool, SEL("drain"));
			if (!context) return 5;
			for (int k = 0; k < i; k++) if (seen[k] == context) { again++; break; }
			seen[i] = context;

			set_step(1);
			wait_step(2);
			got = 0;
			if (pthread_create(&t, 0, taker, context)) return 6;
			usleep(10000);
			shared += __atomic_load_n(&got, __ATOMIC_SEQ_CST);	// the worker holds it
			set_step(3);
			wait_step(4);
			if (pthread_join(t, &r) || r) return 7;
			set_step(5);
			wait_step(6);
		}
		context = 0;
		set_step(1);
		if (pthread_join(w, &r) || bad) return 8;
		printf("%s: %d contexts, %d with a handle seen before, %d locks not exclusive\n", names[kind], ROUNDS, again, shared);
		if (shared) result = 10 + kind;
	}
	return result;
}
