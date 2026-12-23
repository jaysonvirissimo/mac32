// Small OpenGL calls wait in 32-bit code and run with the thread's next host call
// (guest/rtfast.c, run_queue in src/thunks.c). Nothing may show that they waited: the
// order of calls and errors, the values they were given, the current context, other
// threads that use the context, errno, and a thread that ends with calls waiting.
// MAC32_GL_QUEUE=0 and 1 must give the same.
#include <pthread.h>

extern int CGLChoosePixelFormat(const int *, void **, int *);
extern int CGLCreateContext(void *, void *, void **), CGLDestroyContext(void *);
extern int CGLLockContext(void *), CGLUnlockContext(void *), CGLSetCurrentContext(void *);
extern void *CGLGetCurrentContext(void);
extern unsigned glGetError(void);
extern int *__error(void), getpid(void), close(int);
extern void glGetIntegerv(unsigned, int *);
extern void glActiveTexture(unsigned), glBindTexture(unsigned, unsigned), glBindBuffer(unsigned, unsigned), glBindProgramARB(unsigned, unsigned);
extern void glVertexAttribPointer(unsigned, int, unsigned, unsigned char, int, const void *);
extern void glGetVertexAttribiv(unsigned, unsigned, int *), glGetVertexAttribPointerv(unsigned, unsigned, void **);
extern void glProgramEnvParameter4fvARB(unsigned, unsigned, const float *), glGetProgramEnvParameterfvARB(unsigned, unsigned, float *);
extern void glProgramLocalParameters4fvEXT(unsigned, unsigned, int, const float *), glGetProgramLocalParameterfvARB(unsigned, unsigned, float *);
extern void *dlsym(void *, const char *);
extern const void *CFStringCreateWithCString(const void *, const char *, unsigned);
extern void *NSClassFromString(const void *), *sel_registerName(const char *);
extern void *objc_msgSend(void *, void *, ...);
#define SEL(s) sel_registerName(s)
static void *class(const char *name) { return NSClassFromString(CFStringCreateWithCString(0, name, 0x08000100)); }

enum { TEXTURE0 = 0x84C0, TEXTURE_2D = 0x0DE1, TEXTURE_BINDING = 0x8069, ACTIVE = 0x84E0, ARRAY = 0x8892, ARRAY_BINDING = 0x8894,
       VERTEX_PROGRAM = 0x8620, FLOAT = 0x1406, BYTES = 0x1401, INVALID_ENUM = 0x500, INVALID_VALUE = 0x501 };
static int get(unsigned what) { int v = -1; glGetIntegerv(what, &v); return v; }
static int texture(int unit) { glActiveTexture(TEXTURE0 + unit); return get(TEXTURE_BINDING); }

static void *format, *c;
static int enter(void) { return CGLLockContext(c) || CGLSetCurrentContext(c); }
static int leave(void) { return CGLUnlockContext(c) || CGLSetCurrentContext(0); }

// binds, lets the context go, and then makes no host call until main has used it
static int gone, go_on;
static void *hand_over(void *arg)
{
	if (enter()) return (void *)1;
	glActiveTexture(TEXTURE0 + 2);
	glBindTexture(TEXTURE_2D, 77);
	if (leave()) return (void *)2;
	__atomic_store_n(&gone, 1, __ATOMIC_SEQ_CST);
	while (!__atomic_load_n(&go_on, __ATOMIC_SEQ_CST)) ;
	return CGLGetCurrentContext() ? (void *)3 : 0;
}

// ends with a call waiting
static void *ends(void *arg)
{
	if (enter()) return (void *)1;
	if (CGLUnlockContext(c) || CGLGetCurrentContext() != c) return (void *)2;	// main only waits
	glActiveTexture(TEXTURE0 + 1);
	glBindTexture(TEXTURE_2D, (unsigned)(unsigned long)arg);
	return 0;
}
static int run(void *(*f)(void *), void *arg)
{
	pthread_t t;
	void *r;
	return pthread_create(&t, 0, f, arg) || pthread_join(t, &r) || r;
}
static int *err;
static void called_back(void) { glActiveTexture(TEXTURE0 + 3); glBindTexture(TEXTURE_2D, 33); *err = 71; }

int main(void)
{
	const int attributes[] = { 73, 0 };
	int count = 0;
	if (CGLChoosePixelFormat(attributes, &format, &count) || !format || CGLCreateContext(format, 0, &c) || !c) return 1;

	// the current context, asked in CGL and in AppKit
	if (enter() || CGLGetCurrentContext() != c) return 2;
	if (leave() || CGLGetCurrentContext()) return 3;
	static const unsigned want[] = { 73, 0 };
	void *f = objc_msgSend(objc_msgSend(class("NSOpenGLPixelFormat"), SEL("alloc")), SEL("initWithAttributes:"), want);
	void *ns = f ? objc_msgSend(objc_msgSend(class("NSOpenGLContext"), SEL("alloc")), SEL("initWithFormat:shareContext:"), f, (void *)0) : 0;
	void *nc = ns ? objc_msgSend(ns, SEL("CGLContextObj")) : 0;
	if (!nc) return 4;
	objc_msgSend(ns, SEL("makeCurrentContext"));
	if (CGLGetCurrentContext() != nc) return 5;
	CGLSetCurrentContext(0);
	if (objc_msgSend(class("NSOpenGLContext"), SEL("currentContext"))) return 6;
	if (CGLLockContext(nc) || CGLSetCurrentContext(nc) || objc_msgSend(class("NSOpenGLContext"), SEL("currentContext")) != ns) return 7;
	if (CGLUnlockContext(nc) || CGLSetCurrentContext(0)) return 8;
	if (CGLSetCurrentContext(c) || CGLGetCurrentContext() != c || CGLSetCurrentContext(0)) return 9;	// not locked

	// order, with calls that wait, one that does not, and one through dlsym
	if (enter()) return 10;
	void (*direct)(unsigned) = (void (*)(unsigned))dlsym((void *)-2, "glActiveTexture");
	if (!direct) return 11;
	glActiveTexture(TEXTURE0 + 1); glBindTexture(TEXTURE_2D, 11);
	glActiveTexture(TEXTURE0); glBindTexture(TEXTURE_2D, 10);
	direct(TEXTURE0 + 2);
	glBindTexture(TEXTURE_2D, 12);
	if (get(ACTIVE) != TEXTURE0 + 2 || texture(0) != 10 || texture(1) != 11 || texture(2) != 12) return 12;
	glBindBuffer(ARRAY, 5);
	if (get(ARRAY_BINDING) != 5) return 13;
	glBindBuffer(ARRAY, 0);

	// errors come from the call that made them, once, and the first one wins
	if (glGetError()) return 14;
	glActiveTexture(1);
	glVertexAttribPointer(0, 9, FLOAT, 0, 0, 0);
	if (glGetError() != INVALID_ENUM) return 15;
	while (glGetError()) ;
	glVertexAttribPointer(0, 9, FLOAT, 0, 0, 0);
	if (glGetError() != INVALID_VALUE || glGetError()) return 16;

	// arguments
	static float vertices[8];
	void *p = 0;
	int size = 0, type = 0, normalized = 0, stride = 0;
	glVertexAttribPointer(3, 4, BYTES, 1, 24, vertices);
	glGetVertexAttribPointerv(3, 0x8645, &p);
	glGetVertexAttribiv(3, 0x8623, &size); glGetVertexAttribiv(3, 0x8625, &type);
	glGetVertexAttribiv(3, 0x886A, &normalized); glGetVertexAttribiv(3, 0x8624, &stride);
	if (p != vertices || size != 4 || type != BYTES || normalized != 1 || stride != 24) return 17;

	// values are those at the time of the call
	float v[3][4], r[4];
	glBindProgramARB(VERTEX_PROGRAM, 9);
	for (int i = 0; i < 12; i++) v[i / 4][i % 4] = i + 1;
	glProgramLocalParameters4fvEXT(VERTEX_PROGRAM, 4, 3, v[0]);
	glProgramEnvParameter4fvARB(VERTEX_PROGRAM, 7, v[1]);
	for (int i = 0; i < 12; i++) v[i / 4][i % 4] = -1;
	for (int k = 0; k < 3; k++) {
		glGetProgramLocalParameterfvARB(VERTEX_PROGRAM, 4 + k, r);
		for (int i = 0; i < 4; i++) if (r[i] != 4 * k + i + 1) return 18;
	}
	glGetProgramEnvParameterfvARB(VERTEX_PROGRAM, 7, r);
	for (int i = 0; i < 4; i++) if (r[i] != 5 + i) return 19;
	glProgramLocalParameters4fvEXT(VERTEX_PROGRAM, 0, -1, v[0]);
	if (glGetError() != INVALID_VALUE) return 20;
	glBindProgramARB(VERTEX_PROGRAM, 0);

	// many more than the queue holds
	for (int i = 0; i < 5000; i++) {
		r[0] = r[1] = r[2] = r[3] = i;
		glProgramEnvParameter4fvARB(VERTEX_PROGRAM, i % 90, r);
	}
	for (int k = 0; k < 90; k++) {
		glGetProgramEnvParameterfvARB(VERTEX_PROGRAM, k, r);
		int last = 4999 - (4999 - k) % 90;
		if (r[0] != last || r[3] != last) return 21;
	}

	// a callback from the host
	pthread_once_t once = PTHREAD_ONCE_INIT;
	glActiveTexture(TEXTURE0);
	err = __error();
	pthread_once(&once, called_back);
	if (*err != 71 || __error() != err || *err != 71) return 32;
	glBindTexture(TEXTURE_2D, 34);
	if (get(ACTIVE) != TEXTURE0 + 3 || texture(3) != 34 || texture(0) != 10) return 22;
	if (glGetError()) return 23;

	// errno: what the program wrote after a call that waits, and what a failed call left
	glActiveTexture(TEXTURE0 + 3);
	*err = 72;
	getpid();
	if (*err != 72) return 33;
	glBindTexture(TEXTURE_2D, 35);
	if (close(-1) != -1 || *err != 9) return 34;
	glBindTexture(TEXTURE_2D, 34);
	if (*err != 9 || get(ACTIVE) != TEXTURE0 + 3 || *err != 9) return 35;
	if (glGetError() || leave()) return 23;

	// another thread takes the context while the first has a clear waiting
	pthread_t t;
	void *result;
	if (pthread_create(&t, 0, hand_over, 0)) return 24;
	while (!__atomic_load_n(&gone, __ATOMIC_SEQ_CST)) ;
	if (enter() || get(ACTIVE) != TEXTURE0 + 2 || texture(2) != 77 || leave()) return 25;
	__atomic_store_n(&go_on, 1, __ATOMIC_SEQ_CST);
	if (pthread_join(t, &result) || result) return 26;

	// threads that end with calls waiting; each gives its queue back
	for (int i = 1; i <= 200; i++) if (run(ends, (void *)(unsigned long)(1000 + i))) return 27;
	if (enter() || get(ACTIVE) != TEXTURE0 + 1 || texture(1) != 1200) return 28;

	// destroyed right after a clear, and a new one
	if (leave() || CGLDestroyContext(c) || CGLGetCurrentContext()) return 29;
	if (CGLCreateContext(format, 0, &c) || enter() || texture(1) || glGetError() || leave()) return 30;
	return CGLDestroyContext(c) ? 31 : 0;
}
