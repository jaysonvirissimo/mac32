// pthreads for the guest. i386 sizes: mutex 44, cond 28, mutexattr 12,
// condattr 8, attr 40 bytes; pthread_t and pthread_key_t are 4 bytes.
// Guest mutex/cond objects keep their signature word and hold a pointer to
// a real host object at offset 8, made on first use, so statically
// initialized objects (PTHREAD_MUTEX_INITIALIZER) work too.
#include "thunks.h"
#include <string.h>
#include <pthread.h>
#include <sched.h>
#include <errno.h>
#include <signal.h>
#include <setjmp.h>
#include <sys/mman.h>
#include <stdatomic.h>
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <OpenGL/OpenGL.h>

#define OUR_MUTEX_SIG 0x4d334d58	// "XM3M"
#define OUR_COND_SIG  0x4d334358
#define SIG_MUTEX_INIT     0x32AAABA7
#define SIG_MUTEX_ERRCHK   0x32AAABA1
#define SIG_MUTEX_RECURSE  0x32AAABA2

static pthread_mutex_t create_lock = PTHREAD_MUTEX_INITIALIZER;

static pthread_mutex_t *host_mutex(g32 g, int type_if_new)
{
	uint32_t *w = G2H(g);
	uint64_t hp;
	memcpy(&hp, &w[2], 8);
	if (w[0] == OUR_MUTEX_SIG && hp) return (pthread_mutex_t *)(uintptr_t)hp;
	pthread_mutex_lock(&create_lock);
	memcpy(&hp, &w[2], 8);
	if (!(w[0] == OUR_MUTEX_SIG && hp)) {
		int type = type_if_new;
		if (type < 0) type = w[0] == SIG_MUTEX_RECURSE ? PTHREAD_MUTEX_RECURSIVE
			  : w[0] == SIG_MUTEX_ERRCHK ? PTHREAD_MUTEX_ERRORCHECK : PTHREAD_MUTEX_NORMAL;
		pthread_mutexattr_t a;
		pthread_mutexattr_init(&a);
		pthread_mutexattr_settype(&a, type);
		pthread_mutex_t *m = malloc(sizeof *m);
		pthread_mutex_init(m, &a);
		pthread_mutexattr_destroy(&a);
		hp = (uint64_t)(uintptr_t)m;
		memcpy(&w[2], &hp, 8);
		atomic_thread_fence(memory_order_release);
		w[0] = OUR_MUTEX_SIG;
	}
	pthread_mutex_unlock(&create_lock);
	return (pthread_mutex_t *)(uintptr_t)hp;
}

static void t_mutex_init(uint32_t *args, struct hres *r)
{
	uint32_t *w = G2H(A(0));
	int type = PTHREAD_MUTEX_NORMAL;
	if (A(1)) type = (int)((uint32_t *)G2H(A(1)))[1];
	memset(w, 0, 44);
	host_mutex(A(0), type);
	RET(0);
}
static void t_mutex_destroy(uint32_t *args, struct hres *r)
{
	uint32_t *w = G2H(A(0));
	uint64_t hp;
	memcpy(&hp, &w[2], 8);
	if (w[0] == OUR_MUTEX_SIG && hp) {
		pthread_mutex_destroy((void *)(uintptr_t)hp);
		free((void *)(uintptr_t)hp);
	}
	memset(w, 0, 44);
	RET(0);
}
static void t_mutex_lock(uint32_t *args, struct hres *r) { RET(pthread_mutex_lock(host_mutex(A(0), -1))); }
static void t_mutex_trylock(uint32_t *args, struct hres *r) { RET(pthread_mutex_trylock(host_mutex(A(0), -1))); }
static void t_mutex_unlock(uint32_t *args, struct hres *r) { RET(pthread_mutex_unlock(host_mutex(A(0), -1))); }

// mutexattr: [sig][type][pshared]
static void t_mutexattr_init(uint32_t *args, struct hres *r) { uint32_t *w = G2H(A(0)); w[0] = 0x4d544154; w[1] = PTHREAD_MUTEX_NORMAL; w[2] = 0; RET(0); }
static void t_mutexattr_destroy(uint32_t *args, struct hres *r) { (void)args; RET(0); }
static void t_mutexattr_settype(uint32_t *args, struct hres *r) { ((uint32_t *)G2H(A(0)))[1] = A(1); RET(0); }
static void t_mutexattr_gettype(uint32_t *args, struct hres *r) { *(uint32_t *)G2H(A(1)) = ((uint32_t *)G2H(A(0)))[1]; RET(0); }
static void t_mutexattr_setpshared(uint32_t *args, struct hres *r) { ((uint32_t *)G2H(A(0)))[2] = A(1); RET(0); }

static pthread_cond_t *host_cond(g32 g)
{
	uint32_t *w = G2H(g);
	uint64_t hp;
	memcpy(&hp, &w[2], 8);
	if (w[0] == OUR_COND_SIG && hp) return (pthread_cond_t *)(uintptr_t)hp;
	pthread_mutex_lock(&create_lock);
	memcpy(&hp, &w[2], 8);
	if (!(w[0] == OUR_COND_SIG && hp)) {
		pthread_cond_t *c = malloc(sizeof *c);
		pthread_cond_init(c, NULL);
		hp = (uint64_t)(uintptr_t)c;
		memcpy(&w[2], &hp, 8);
		atomic_thread_fence(memory_order_release);
		w[0] = OUR_COND_SIG;
	}
	pthread_mutex_unlock(&create_lock);
	return (pthread_cond_t *)(uintptr_t)hp;
}
static void t_cond_init(uint32_t *args, struct hres *r) { memset(G2H(A(0)), 0, 28); host_cond(A(0)); RET(0); }
static void t_cond_destroy(uint32_t *args, struct hres *r)
{
	uint32_t *w = G2H(A(0));
	uint64_t hp;
	memcpy(&hp, &w[2], 8);
	if (w[0] == OUR_COND_SIG && hp) {
		pthread_cond_destroy((void *)(uintptr_t)hp);
		free((void *)(uintptr_t)hp);
	}
	memset(w, 0, 28);
	RET(0);
}
// MAC32_JOINLOG: where each thread is waiting, so a stuck join can say why
static struct { pthread_t t; g32 ret, ebp; } waits[256];
// MAC32_WAITDUMP=<seconds>: list every thread blocked on a condition, that often
static void *wait_dump(void *arg)
{
	extern void guest_backtrace(g32 ret, g32 ebp);
	for (;;) {
		sleep((unsigned)(uintptr_t)arg);
		fprintf(stderr, "[mac32] ---- threads waiting on a condition ----\n");
		for (int i = 0; i < 256; i++)
			if (waits[i].t && waits[i].ret) {
				fprintf(stderr, "[mac32] thread %p:\n", (void *)waits[i].t);
				guest_backtrace(waits[i].ret, waits[i].ebp);
			}
	}
	return NULL;
}
static void note_wait(uint32_t *args, int on)
{
	static int enabled = -1;
	if (enabled < 0) {
		const char *wd = getenv("MAC32_WAITDUMP");
		enabled = getenv("MAC32_JOINLOG") != NULL || wd != NULL;
		if (wd && atoi(wd) > 0) {
			pthread_t t;
			pthread_create(&t, NULL, wait_dump, (void *)(uintptr_t)atoi(wd));
			pthread_detach(t);
		}
	}
	if (!enabled) return;
	pthread_t me = pthread_self();
	int free_i = -1;
	for (int i = 0; i < 256; i++) {
		if (waits[i].t == me) { waits[i].ret = on ? args[-1] : 0; waits[i].ebp = args[-3]; return; }
		if (!waits[i].t && free_i < 0) free_i = i;
	}
	if (on && free_i >= 0) waits[free_i] = (typeof(waits[0])){ me, args[-1], args[-3] };
}
static void t_cond_signal(uint32_t *args, struct hres *r) { RET(pthread_cond_signal(host_cond(A(0)))); }
static void t_cond_broadcast(uint32_t *args, struct hres *r) { RET(pthread_cond_broadcast(host_cond(A(0)))); }
static void t_cond_wait(uint32_t *args, struct hres *r)
{
	note_wait(args, 1);
	RET(pthread_cond_wait(host_cond(A(0)), host_mutex(A(1), -1)));
	note_wait(args, 0);
}
static void t_cond_timedwait(uint32_t *args, struct hres *r)
{
	int32_t *g = G2H(A(2));
	struct timespec ts = { g[0], g[1] };
	note_wait(args, 1);
	RET(pthread_cond_timedwait(host_cond(A(0)), host_mutex(A(1), -1), &ts));
	note_wait(args, 0);
}
static void t_condattr_init(uint32_t *args, struct hres *r) { memset(G2H(A(0)), 0, 8); RET(0); }
static void t_condattr_destroy(uint32_t *args, struct hres *r) { (void)args; RET(0); }

// ---- threads ---------------------------------------------------------------
// Guest pthread_t is a pointer to this 16-byte guest record.
struct gthread { uint64_t host; uint32_t retval; g32 fn; g32 stack_base; uint32_t stack_size; };	// fn: start routine, for logs
static __thread g32 self_rec;
static void publish_self(void);
static __thread jmp_buf *exit_jb;
static __thread uint32_t exit_value;

static g32 thread_record(pthread_t t)
{
	g32 g = gcalloc(1, sizeof(struct gthread));
	((struct gthread *)G2H(g))->host = (uint64_t)(uintptr_t)t;
	return g;
}
static pthread_t rec_host(g32 g) { return (pthread_t)(uintptr_t)((struct gthread *)G2H(g))->host; }

struct start { g32 fn, arg, rec; uint32_t stack; dispatch_semaphore_t go; };

// threads made by pthread_create_suspended_np wait here until thread_resume
static pthread_mutex_t susp_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { mach_port_t port; dispatch_semaphore_t go; } suspended[64];

static void *thread_main(void *p)
{
	struct start s = *(struct start *)p;
	free(p);
	if (s.go) dispatch_semaphore_wait(s.go, DISPATCH_TIME_FOREVER);
	cpu_thread_init(s.stack);
	self_rec = s.rec;
	publish_self();
	if (self_rec) { struct gthread *t = G2H(self_rec); cpu_stack_bounds(&t->stack_base, &t->stack_size); }
	jmp_buf jb;
	uint64_t tsd = cpu_tsd_get();
	if (_setjmp(jb)) {		// the guest called pthread_exit
		exit_jb = NULL;
		cpu_tsd_set(tsd);
		return (void *)(uintptr_t)exit_value;
	}
	exit_jb = &jb;
	errno = 0;	// not an error of the program's
	uint32_t rv = (uint32_t)gcall(s.fn, 1, s.arg);
	exit_jb = NULL;
	return (void *)(uintptr_t)rv;
}

// pthread_exit from guest code: leave the guest frames by jumping back to
// thread_main (a host pthread_exit from inside a 32-bit call wedges Rosetta)
static void t_pthread_exit(uint32_t *args, struct hres *r)
{
	(void)r;
	if (exit_jb) { exit_value = A(0); _longjmp(*exit_jb, 1); }
	exit(0);	// the main thread: the program is done
}

// attr: [sig][stacksize][detach][...]
#define ATTR_SIG 0x41545452
static void t_attr_init(uint32_t *args, struct hres *r) { uint32_t *w = G2H(A(0)); memset(w, 0, 40); w[0] = ATTR_SIG; w[1] = 512 << 10; w[2] = PTHREAD_CREATE_JOINABLE; RET(0); }
static void t_attr_destroy(uint32_t *args, struct hres *r) { (void)args; RET(0); }
static void t_attr_setstacksize(uint32_t *args, struct hres *r) { ((uint32_t *)G2H(A(0)))[1] = A(1); RET(0); }
static void t_attr_getstacksize(uint32_t *args, struct hres *r) { *(uint32_t *)G2H(A(1)) = ((uint32_t *)G2H(A(0)))[1]; RET(0); }
static void t_attr_setdetachstate(uint32_t *args, struct hres *r) { ((uint32_t *)G2H(A(0)))[2] = A(1); RET(0); }
static void t_attr_noop(uint32_t *args, struct hres *r) { (void)args; RET(0); }

static void create_thread(uint32_t *args, struct hres *r, int suspended_start);
static void t_create(uint32_t *args, struct hres *r) { create_thread(args, r, 0); }
static void t_create_suspended(uint32_t *args, struct hres *r) { create_thread(args, r, 1); }
static void t_thread_resume(uint32_t *args, struct hres *r)
{
	if (getenv("MAC32_JOINLOG")) {
		extern void guest_backtrace(g32 ret, g32 ebp);
		fprintf(stderr, "[mac32] thread_resume(%#x)\n", A(0));
		guest_backtrace(args[-1], args[-3]);
	}
	pthread_mutex_lock(&susp_lock);
	for (int i = 0; i < 64; i++)
		if (suspended[i].go && suspended[i].port == A(0)) {
			dispatch_semaphore_signal(suspended[i].go);
			suspended[i].go = NULL;
			pthread_mutex_unlock(&susp_lock);
			RET(0);
			return;
		}
	pthread_mutex_unlock(&susp_lock);
	RET(thread_resume(A(0)));
}
static void t_thread_policy_set(uint32_t *args, struct hres *r) { (void)args; RET(0); }	// scheduling hints: ignored

static void create_thread(uint32_t *args, struct hres *r, int suspended_start)
{
	struct start *s = calloc(1, sizeof *s);
	if (suspended_start) s->go = dispatch_semaphore_create(0);
	uint32_t stack = 512 << 10;
	int detach = PTHREAD_CREATE_JOINABLE;
	if (A(1)) {
		uint32_t *a = G2H(A(1));
		if (a[0] == ATTR_SIG) { stack = a[1]; detach = (int)a[2]; }
	}
	// host code (AppKit, the ObjC runtime) runs on this stack too, and it is
	// deep: sizes chosen for 32-bit code alone overflow (VLC's interface thread)
	if (stack < (8u << 20)) stack = 8u << 20;
	s->fn = A(2);
	s->arg = A(3);
	s->stack = stack;
	s->rec = gcalloc(1, sizeof(struct gthread));
	((struct gthread *)G2H(s->rec))->fn = A(2);
	pthread_attr_t ha;
	pthread_attr_init(&ha);
	pthread_attr_setdetachstate(&ha, detach);
	pthread_t t;
	g32 rec = s->rec;
	dispatch_semaphore_t go = s->go;	// the new thread frees s as soon as it starts
	int rc = pthread_create(&t, &ha, thread_main, s);
	pthread_attr_destroy(&ha);
	if (rc) { RET(rc); return; }	// s is freed by nobody: rare
	((struct gthread *)G2H(rec))->host = (uint64_t)(uintptr_t)t;
	*(g32 *)G2H(A(0)) = rec;
	if (suspended_start) {
		if (getenv("MAC32_JOINLOG")) {
			g32 off;
			const char *n = macho_addr_name(A(2), &off);
			fprintf(stderr, "[mac32] created suspended thread %#x port %#x at %s+%#x\n", rec, pthread_mach_thread_np(t), n ? n : "?", off);
		}
		pthread_mutex_lock(&susp_lock);
		for (int i = 0; i < 64; i++)
			if (!suspended[i].go) { suspended[i].port = pthread_mach_thread_np(t); suspended[i].go = go; break; }
		pthread_mutex_unlock(&susp_lock);
	}
	RET(0);
}
static void t_join(uint32_t *args, struct hres *r)
{
	void *rv;
	if (getenv("MAC32_JOINLOG")) {
		g32 off, fn = ((struct gthread *)G2H(A(0)))->fn;
		const char *n = macho_addr_name(fn, &off);
		fprintf(stderr, "[mac32] join thread %#x started at %s+%#x\n", A(0), n ? n : "?", off);
		sleep(3);
		extern void guest_backtrace(g32 ret, g32 ebp);
		for (int i = 0; i < 256; i++)
			if (waits[i].t == rec_host(A(0)) && waits[i].ret) {
				fprintf(stderr, "[mac32] it is waiting on a condition:\n");
				guest_backtrace(waits[i].ret, waits[i].ebp);
			}
	}
	int rc = pthread_join(rec_host(A(0)), &rv);
	if (getenv("MAC32_JOINLOG")) fprintf(stderr, "[mac32] joined %#x: %d\n", A(0), rc);
	if (!rc && A(1)) *(g32 *)G2H(A(1)) = (g32)(uintptr_t)rv;
	RET(rc);
}
static void t_detach(uint32_t *args, struct hres *r) { RET(pthread_detach(rec_host(A(0)))); }
static void t_self(uint32_t *args, struct hres *r)
{
	(void)args;
	if (!self_rec) self_rec = thread_record(pthread_self());
	publish_self();
	RET(self_rec);
}
// pthread_get_stackaddr_np / _stacksize_np: the guest stack (its top, as on a
// Mac, and its size). The current thread asks its own; a thread mac32 started
// has the numbers in its record.
static int stack_of(g32 rec, g32 *base, uint32_t *size)
{
	if (rec == self_rec || (rec && rec_host(rec) == pthread_self())) { cpu_stack_bounds(base, size); return *size != 0; }
	if (!rec) return 0;
	struct gthread *t = G2H(rec);
	*base = t->stack_base;
	*size = t->stack_size;
	return *size != 0;
}
static void t_get_stackaddr(uint32_t *args, struct hres *r)
{
	g32 base; uint32_t size;
	RET(stack_of(A(0), &base, &size) ? base + size : 0);
}
static void t_get_stacksize(uint32_t *args, struct hres *r)
{
	g32 base; uint32_t size;
	RET(stack_of(A(0), &base, &size) ? size : 0);
}
static void t_equal(uint32_t *args, struct hres *r) { RET(A(0) == A(1) || (A(0) && A(1) && rec_host(A(0)) == rec_host(A(1)))); }	// 0 = "no thread" (NSPR)
static void t_kill(uint32_t *args, struct hres *r) { RET(pthread_kill(rec_host(A(0)), (int)A(1))); }
static void t_getschedparam(uint32_t *args, struct hres *r)
{
	int pol;
	struct sched_param sp;
	int rc = pthread_getschedparam(rec_host(A(0)), &pol, &sp);
	if (!rc) { *(int32_t *)G2H(A(1)) = pol; memcpy(G2H(A(2)), &sp, 8); }
	RET(rc);
}
static void t_setschedparam(uint32_t *args, struct hres *r)
{
	struct sched_param sp;
	memcpy(&sp, G2H(A(2)), 8);
	RET(pthread_setschedparam(rec_host(A(0)), (int)A(1), &sp));
}
static void t_mach_thread_np(uint32_t *args, struct hres *r) { RET(pthread_mach_thread_np(rec_host(A(0)))); }
static void t_setname_np(uint32_t *args, struct hres *r) { RET(pthread_setname_np(G2H(A(0)))); }

// Keys. i386 code may read and write a key's slot inline at %gs:4*key, and the
// host's thread data is what %gs reaches, with 8-byte slots. So a guest key is
// twice a real host key: 4*key is then the low word of that host slot, and
// inline code, guest/rtfast.c and these functions all use the same word. (A key
// numbered from 1 would overwrite the host's pthread_self, which is in slot 0.)
// Values are 32 bits, stored zero-extended. The design is PipeKnight's.
enum { KEY_LIMIT = 2048 };		// guest/rtfast.c has the same limit
static _Atomic uint8_t *guest_keys;	// in guest memory: 1 for each key the guest holds
static pthread_key_t identity_key;	// its slot holds the guest's pthread_self record
static pthread_key_t lock_key;		// its slot: the OpenGL context lock this thread holds (guest/rtfast.c)
static pthread_key_t queue_key;		// its slot: the thread's queue of calls that wait (guest/rtfast.c), made on first use
unsigned long queue_offset;
static void free_queue(void *q) { low_free(H2G(q)); }
static void t_new_call_queue(uint32_t *args, struct hres *r)
{
	(void)args;
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	extern void queue_init(void);
	pthread_once(&once, queue_init);
	g32 q = low_pages(sizeof(struct call_queue), PROT_READ | PROT_WRITE);
	if (pthread_setspecific(queue_key, G2H(q))) die("no memory for a thread's call queue");
	LOG("small OpenGL calls of this thread wait for its next host call\n");
	RET(q);
}
static void init_queue_offset(g32 a) { *(uint32_t *)G2H(a) = (uint32_t)queue_offset; }
static void publish_self(void) { pthread_setspecific(identity_key, (void *)(uintptr_t)self_rec); }	// guest/rtfast.c reads it there
static void init_guest_keys(g32 a) { *(g32 *)G2H(a) = H2G(guest_keys); }
static void init_identity_offset(g32 a) { *(uint32_t *)G2H(a) = (uint32_t)(identity_key * sizeof(void *)); }
static void init_lock_offset(g32 a) { *(uint32_t *)G2H(a) = (uint32_t)(lock_key * sizeof(void *)); }
// The host has only the outer one of the locks that guest/rtfast.c counts. Before
// an unlock that is not counted there, give the host the others too and end the count.
void cgl_lock_to_host(CGLContextObj c)
{
	uint64_t held = (uint64_t)(uintptr_t)pthread_getspecific(lock_key);	// low word the handle, high word the depth
	if (!held || !c || (g32)held != hobj_wrap(c)) return;
	pthread_setspecific(lock_key, NULL);
	for (uint32_t depth = (uint32_t)(held >> 32); depth > 1; depth--)
		if (CGLLockContext(c)) die("cannot lock an OpenGL context that this thread holds");
}
static int valid_key(uint32_t k) { return k < KEY_LIMIT && atomic_load_explicit(&guest_keys[k], memory_order_acquire); }

static void t_key_create(uint32_t *args, struct hres *r)
{
	pthread_key_t hk;
	int rc = pthread_key_create(&hk, NULL);	// TODO: guest destructors
	if (rc) { RET(rc); return; }
	uint32_t k = (uint32_t)hk * 2;
	if (k >= KEY_LIMIT) { pthread_key_delete(hk); RET(EAGAIN); return; }
	atomic_store_explicit(&guest_keys[k], 1, memory_order_release);
	*(uint32_t *)G2H(A(0)) = k;
	RET(0);
}
static void t_key_delete(uint32_t *args, struct hres *r)
{
	uint32_t k = A(0);
	if (k >= KEY_LIMIT || !atomic_exchange(&guest_keys[k], 0)) { RET(EINVAL); return; }
	RET(pthread_key_delete(k / 2));		// the host clears the slot in every thread
}
static void t_getspecific(uint32_t *args, struct hres *r)
{
	RET(valid_key(A(0)) ? (uint32_t)(uintptr_t)pthread_getspecific(A(0) / 2) : 0);
}
static void t_setspecific(uint32_t *args, struct hres *r)
{
	RET(valid_key(A(0)) ? pthread_setspecific(A(0) / 2, (void *)(uintptr_t)A(1)) : EINVAL);
}

// rwlocks: i386 pthread_rwlock_t is 128 bytes; host lock pointer at offset 8,
// made on first use (PTHREAD_RWLOCK_INITIALIZER is just a signature)
#define OUR_RW_SIG 0x4d335752
static pthread_rwlock_t *host_rw(g32 g)
{
	uint32_t *w = G2H(g);
	uint64_t hp;
	memcpy(&hp, &w[2], 8);
	if (w[0] == OUR_RW_SIG && hp) return (pthread_rwlock_t *)(uintptr_t)hp;
	pthread_mutex_lock(&create_lock);
	memcpy(&hp, &w[2], 8);
	if (!(w[0] == OUR_RW_SIG && hp)) {
		pthread_rwlock_t *l = malloc(sizeof *l);
		pthread_rwlock_init(l, NULL);
		hp = (uint64_t)(uintptr_t)l;
		memcpy(&w[2], &hp, 8);
		atomic_thread_fence(memory_order_release);
		w[0] = OUR_RW_SIG;
	}
	pthread_mutex_unlock(&create_lock);
	return (pthread_rwlock_t *)(uintptr_t)hp;
}
static void t_rw_init(uint32_t *args, struct hres *r) { memset(G2H(A(0)), 0, 16); host_rw(A(0)); RET(0); }
static void t_rw_rdlock(uint32_t *args, struct hres *r) { RET(pthread_rwlock_rdlock(host_rw(A(0)))); }
static void t_rw_wrlock(uint32_t *args, struct hres *r) { RET(pthread_rwlock_wrlock(host_rw(A(0)))); }
static void t_rw_tryrdlock(uint32_t *args, struct hres *r) { RET(pthread_rwlock_tryrdlock(host_rw(A(0)))); }
static void t_rw_trywrlock(uint32_t *args, struct hres *r) { RET(pthread_rwlock_trywrlock(host_rw(A(0)))); }
static void t_rw_unlock(uint32_t *args, struct hres *r) { RET(pthread_rwlock_unlock(host_rw(A(0)))); }
static void t_rw_destroy(uint32_t *args, struct hres *r) { (void)args; RET(0); }

// pthread_once: guest pthread_once_t is {sig, 4 bytes}
static pthread_mutex_t once_lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER;
static void t_once(uint32_t *args, struct hres *r)
{
	uint32_t *o = G2H(A(0));
	if (o[1] == 0x4f4e4345) { RET(0); return; }
	pthread_mutex_lock(&once_lock);
	if (o[1] != 0x4f4e4345) {
		gcall(A(1), 0);
		o[1] = 0x4f4e4345;
	}
	pthread_mutex_unlock(&once_lock);
	RET(0);
}

static void t_yield(uint32_t *args, struct hres *r) { (void)args; (void)r; sched_yield(); }

static void t_cancel(uint32_t *args, struct hres *r) { RET(pthread_cancel(rec_host(A(0)))); }
static void t_setcanceltype(uint32_t *args, struct hres *r)
{
	int old = 0;
	int rc = pthread_setcanceltype((int)A(0), &old);
	if (A(1)) *(uint32_t *)G2H(A(1)) = (uint32_t)old;
	RET(rc);
}

static struct hfn pth[] = {
	R("_pthread_exit", t_pthread_exit), R("_pthread_exit$UNIX2003", t_pthread_exit),
	R("_pthread_cancel", t_cancel), R("_pthread_cancel$UNIX2003", t_cancel),
	R("_pthread_setcanceltype", t_setcanceltype), R("_pthread_setcanceltype$UNIX2003", t_setcanceltype),
	R("_pthread_mutex_init", t_mutex_init), R("_pthread_mutex_destroy", t_mutex_destroy),
	R("_pthread_mutex_lock", t_mutex_lock), R("_pthread_mutex_trylock", t_mutex_trylock),
	R("_pthread_mutex_unlock", t_mutex_unlock),
	R("_pthread_mutexattr_init", t_mutexattr_init), R("_pthread_mutexattr_destroy", t_mutexattr_destroy),
	R("_pthread_mutexattr_settype", t_mutexattr_settype), R("_pthread_mutexattr_gettype", t_mutexattr_gettype),
	R("_pthread_mutexattr_setpshared", t_mutexattr_setpshared),
	R("_pthread_cond_init", t_cond_init), R("_pthread_cond_destroy", t_cond_destroy),
	R("_pthread_cond_signal", t_cond_signal), R("_pthread_cond_broadcast", t_cond_broadcast),
	R("_pthread_cond_wait", t_cond_wait), R("_pthread_cond_timedwait", t_cond_timedwait),
	R("_pthread_condattr_init", t_condattr_init), R("_pthread_condattr_destroy", t_condattr_destroy),
	R("_pthread_attr_init", t_attr_init), R("_pthread_attr_destroy", t_attr_destroy),
	R("_pthread_get_stackaddr_np", t_get_stackaddr), R("_pthread_get_stacksize_np", t_get_stacksize),
	R("_pthread_attr_setstacksize", t_attr_setstacksize), R("_pthread_attr_getstacksize", t_attr_getstacksize),
	R("_pthread_attr_setdetachstate", t_attr_setdetachstate),
	R("_pthread_attr_setschedparam", t_attr_noop), R("_pthread_attr_setschedpolicy", t_attr_noop),
	R("_pthread_attr_setscope", t_attr_noop), R("_pthread_attr_setinheritsched", t_attr_noop),
	R("_pthread_create", t_create), R("_pthread_create_suspended_np", t_create_suspended),
	R("_thread_resume", t_thread_resume), R("_thread_policy_set", t_thread_policy_set), R("_pthread_join", t_join), R("_pthread_detach", t_detach),
	G("_pthread_main_np", pthread_main_np, "i:"),	// the program's main runs on the host main thread
	R("_pthread_self", t_self), R("_pthread_equal", t_equal), R("_pthread_kill", t_kill),
	R("_pthread_getschedparam", t_getschedparam), R("_pthread_setschedparam", t_setschedparam),
	R("_pthread_mach_thread_np", t_mach_thread_np), R("_pthread_setname_np", t_setname_np),
	R("_pthread_key_create", t_key_create), R("_pthread_key_delete", t_key_delete),
	R("_pthread_getspecific", t_getspecific), R("_pthread_setspecific", t_setspecific),
	// the host versions, for guest/rtfast.c when it cannot answer by itself
	D("_mac32_identity_offset", 4, init_identity_offset), D("_mac32_guest_keys", 4, init_guest_keys),
	D("_mac32_lock_offset", 4, init_lock_offset), D("_mac32_queue_offset", 4, init_queue_offset),
	R("_mac32_host_new_call_queue", t_new_call_queue),
	R("_mac32_host_pthread_self", t_self), R("_mac32_host_pthread_equal", t_equal),
	R("_mac32_host_pthread_getspecific", t_getspecific), R("_mac32_host_pthread_setspecific", t_setspecific),
	R("_pthread_once", t_once),
	R("_pthread_rwlock_init", t_rw_init), R("_pthread_rwlock_destroy", t_rw_destroy),
	R("_pthread_rwlock_rdlock", t_rw_rdlock), R("_pthread_rwlock_wrlock", t_rw_wrlock),
	R("_pthread_rwlock_tryrdlock", t_rw_tryrdlock), R("_pthread_rwlock_trywrlock", t_rw_trywrlock),
	R("_pthread_rwlock_unlock", t_rw_unlock),
	R("_pthread_yield_np", t_yield), R("_sched_yield", t_yield),
};

void thunks_pthread_init(void)
{
	if (pthread_key_create(&identity_key, NULL) || pthread_key_create(&lock_key, NULL)) die("no host key for the thread identity");
	if (pthread_key_create(&queue_key, free_queue)) die("no host key for the call queue");
	queue_offset = queue_key * sizeof(void *);
	guest_keys = G2H(gcalloc(KEY_LIMIT, 1));
	REGISTER(pth);
}
