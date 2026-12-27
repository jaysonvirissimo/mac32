// Host functions the guest can import, and the dispatcher that calls them.
//
// Guest memory is ordinary process memory below 4 GB, so guest pointers work
// as host pointers. What needs converting: argument widths (the "sig"
// strings), structs whose layout differs between i386 and x86_64, pointers
// the host returns (they must be < 4 GB), and varargs.
//
// sig: "<ret>:<args>". Arg codes: i int32 (sign-extended), u uint32, p pointer,
// l 64-bit int (two slots), d double (two slots), f float.
// Return codes: v, i, u, p, l, d, f (d and f come back in st(0)).
#include "mac32.h"
#include "thunks.h"
#include <OpenGL/OpenGL.h>
#include <string.h>
#include <stdarg.h>
#include <pthread.h>
#include <os/lock.h>
#include <errno.h>
#include <stdatomic.h>

uint64_t host_invoke(void *fn, const uint64_t ints[6], const double fps[8],
		     const uint64_t *stk, long nstk, double *xmm0_out);
g32 make_stub(uint32_t idx);

static struct hfn *table[MAX_HFN];
static uint32_t nhfn;
static os_unfair_lock tlock = OS_UNFAIR_LOCK_INIT;

// name -> entry hash
#define HBITS 14
static struct hfn *hash[1 << HBITS];
static uint32_t hname(const char *s)
{
	uint32_t h = 2166136261u;
	while (*s) h = (h ^ (uint8_t)*s++) * 16777619u;
	return h & ((1 << HBITS) - 1);
}
static struct hfn *hfind(const char *name)
{
	for (uint32_t h = hname(name);; h = (h + 1) & ((1 << HBITS) - 1)) {
		if (!hash[h]) return NULL;
		if (!strcmp(hash[h]->name, name)) return hash[h];
	}
}
static void hadd(struct hfn *f)
{
	uint32_t h = hname(f->name);
	while (hash[h]) h = (h + 1) & ((1 << HBITS) - 1);
	hash[h] = f;
}

void thunk_register(struct hfn *list, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (hfind(list[i].name)) die("duplicate host symbol %s", list[i].name);
		list[i].gl = !strncmp(list[i].name, "_gl", 3);
		hadd(&list[i]);
	}
}

// A generic entry whose arguments are all 32-bit integers, pointers or host object
// handles (i, u, p, o), at most six, and whose return is v, i, u, p or b, can be called directly: the
// arguments go in the six integer registers, with no signature to read per call.
static void plan_fast(struct hfn *f)
{
	const char *s = f->sig;
	if (f->kind != 'G' || !s || !strchr("viupb", s[0]) || s[1] != ':') return;
	uint8_t n = 0, sext = 0, obj = 0;
	for (s += 2; *s; s++, n++) {
		if (n == 6 || !strchr("iupo", *s)) return;
		if (*s == 'i') sext |= 1u << n;
		if (*s == 'o') obj |= 1u << n;
	}
	f->fast_n = n;
	f->fast_sext = sext;
	f->fast_obj = obj;
	f->fast_ret = f->sig[0];
	f->fast = 1;
}

static inline __attribute__((always_inline)) void call_fast(struct hfn *h, uint32_t *a, struct hres *r, void *(*object)(g32))
{
	uint64_t v[6] = {0};
	for (int k = 0; k < h->fast_n; k++)
		v[k] = h->fast_sext >> k & 1 ? (uint64_t)(int64_t)(int32_t)a[k]
		     : h->fast_obj >> k & 1 ? (uint64_t)(uintptr_t)object(a[k]) : a[k];
	// Extra registers are ignored by a callee with fewer parameters (SysV x86_64).
	uint64_t rax = ((uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t))h->fn)
		(v[0], v[1], v[2], v[3], v[4], v[5]);
	switch (h->fast_ret) {
	case 'v': break;
	case 'b': r->rax = rax & 0xff; break;
	case 'p': if (rax >> 32) die("%s returned a high pointer %#llx", h->name, (unsigned long long)rax);
		/* fall through */
	default: r->rax = (uint32_t)rax; break;
	}
}

// ---- string lengths that 32-bit code can read ----
// See hobj_wrap in src/objc.m. KEEPS: the function changes no string it is given.
// CHANGES: it changes its first argument only, and does so before it returns.
// COMPARES: as KEEPS, and 32-bit code compares the two strings itself from now on, if it can.
// NEW, NEW_FIXED: it returns a string that only the program knows, or an immutable one.
#include <CoreFoundation/CoreFoundation.h>
enum { KEEPS = 1, CHANGES = 2, NEW = 4, NEW_FIXED = 8, COMPARES = 16 };
static const struct { const char *name; uint8_t what; } string_calls[] = {
	{ "_mac32_host_CFStringCompareWithOptions", COMPARES },
	{ "_mac32_host_CFStringGetLength", KEEPS }, { "_CFStringGetLength", KEEPS }, { "_CFRelease", KEEPS },
	{ "_CFGetTypeID", KEEPS }, { "_CFEqual", KEEPS }, { "_CFHash", KEEPS },
	{ "_CFStringCompare", KEEPS }, { "_CFStringCompareWithOptions", KEEPS }, { "_CFStringCompareWithOptionsAndLocale", KEEPS },
	{ "_CFStringFind", KEEPS }, { "_CFStringFindWithOptions", KEEPS }, { "_CFStringHasPrefix", KEEPS }, { "_CFStringHasSuffix", KEEPS },
	{ "_CFStringGetCharacterAtIndex", KEEPS }, { "_CFStringGetCharacters", KEEPS }, { "_CFStringGetBytes", KEEPS },
	{ "_CFStringGetCString", KEEPS }, { "_CFStringGetFileSystemRepresentation", KEEPS },
	{ "_CFStringGetMaximumSizeOfFileSystemRepresentation", KEEPS },
	{ "_CFStringGetIntValue", KEEPS }, { "_CFStringGetDoubleValue", KEEPS },
	{ "_CFURLCreateWithFileSystemPath", KEEPS }, { "_CFURLCreateWithFileSystemPathRelativeToBase", KEEPS },
	{ "_CFURLCreateCopyAppendingPathComponent", KEEPS }, { "_CFURLCreateWithString", KEEPS },
	{ "_CFStringAppend", CHANGES }, { "_CFStringAppendCString", CHANGES }, { "_CFStringAppendCharacters", CHANGES },
	{ "_CFStringInsert", CHANGES }, { "_CFStringDelete", CHANGES }, { "_CFStringReplace", CHANGES },
	{ "_CFStringReplaceAll", CHANGES }, { "_CFStringFindAndReplace", CHANGES }, { "_CFStringLowercase", CHANGES },
	{ "_CFStringUppercase", CHANGES }, { "_CFStringTrim", CHANGES }, { "_CFStringTrimWhitespace", CHANGES },
	{ "_CFStringPad", CHANGES }, { "_CFStringNormalize", CHANGES },
	{ "_CFStringCreateMutable", NEW }, { "_CFStringCreateMutableCopy", NEW },
	{ "_CFStringCreateCopy", NEW_FIXED }, { "_CFStringCreateWithSubstring", NEW_FIXED }, { "_CFStringCreateWithBytes", NEW_FIXED },
	{ "_CFStringCreateWithCString", NEW_FIXED }, { "_CFStringCreateWithCharacters", NEW_FIXED },
	{ "_CFStringCreateWithFileSystemRepresentation", NEW_FIXED },
	{ "_CFURLCopyFileSystemPath", NEW_FIXED }, { "_CFURLCopyLastPathComponent", NEW_FIXED },
};
static uint8_t string_kind(const struct hfn *f)
{
	if (f->kind == 'G')
		for (size_t i = 0; i < sizeof string_calls / sizeof string_calls[0]; i++)
			if (!strcmp(f->name, string_calls[i].name)) return string_calls[i].what;
	return 0;
}
static void call_with(void *fn, const char *sig, const char *name, uint32_t *a, struct hres *r, void *(*object)(g32));
static void string_call(struct hfn *h, uint32_t *a, struct hres *r)
{
	g32 first = a[0];
	int known = h->string == CHANGES && hobj_has_length(first);
	void *changed = known ? hobj_unwrap_keep(first) : NULL;
	if (h->fast) call_fast(h, a, r, hobj_unwrap_keep); else call_with(h->fn, h->sig, h->name, a, r, hobj_unwrap_keep);
	if (known) hobj_set_length(first, (uint32_t)CFStringGetLength(changed), 0);
	if (h->string == COMPARES) { hobj_keep_text(first); hobj_keep_text(a[1]); }
	else if (h->string >= NEW && r->rax)
		hobj_set_length((g32)r->rax, (uint32_t)CFStringGetLength(hobj_unwrap_keep((g32)r->rax)), h->string == NEW_FIXED);
}

static g32 bind_entry(struct hfn *f)
{
	if (f->kind == 'D') {
		if (!f->addr) {
			f->addr = gcalloc(1, f->size ? f->size : 4);
			if (f->init) f->init(f->addr);
		}
		return f->addr;
	}
	if (!f->addr) {
		plan_fast(f);
		f->string = string_kind(f);
		f->idx = nhfn;
		table[nhfn++] = f;
		f->addr = make_stub(f->idx);
	}
	return f->addr;
}

g32 host_lookup(const char *name)
{
	os_unfair_lock_lock(&tlock);
	struct hfn *f = hfind(name);
	if (!f) {
		// libSystem symbol variants ($UNIX2003, $NOCANCEL, ...) share a body
		const char *d = strchr(name, '$');
		if (d && strncmp(d, "$INODE64", 8)) {
			char base[256];
			snprintf(base, sizeof base, "%.*s", (int)(d - name), name);
			f = hfind(base);
		}
	}
	// what 32-bit versions call when they need the host (guest/rtfast.c), if it has no entry of its own
	if (!f && !strncmp(name, "_mac32_host_", 12)) {
		char base[256];
		snprintf(base, sizeof base, "_%s", name + 12);
		f = hfind(base);
	}
	// failure stubs made for an earlier image do not count as provided
	g32 a = f && f->kind != 'M' ? bind_entry(f) : 0;
	os_unfair_lock_unlock(&tlock);
	return a;
}

static void call_missing(uint32_t *args, struct hres *r);

g32 missing_stub(const char *name)
{
	os_unfair_lock_lock(&tlock);
	struct hfn *f = hfind(name);
	if (!f) {
		f = calloc(1, sizeof *f);
		f->name = strdup(name);
		f->kind = 'M';
		hadd(f);
	}
	g32 a = bind_entry(f);
	os_unfair_lock_unlock(&tlock);
	return a;
}

const char *hostcall_name(uint32_t idx) { return idx < nhfn ? table[idx]->name : "?"; }

static __thread uint32_t cur_idx;
void guest_backtrace(g32 ret, g32 ebp);
static void call_missing(uint32_t *args, struct hres *r)
{
	(void)r;
	// host-call frame: [ebx][edi][esi][ebp][idx][ret][args...]
	fprintf(stderr, "[mac32] guest called unimplemented function %s\n", table[cur_idx]->name);
	guest_backtrace(args[-1], args[-3]);
	die("unimplemented: %s", table[cur_idx]->name);
}

void call_sig(void *fn, const char *sig, const char *name, uint32_t *a, struct hres *r);

// a dynamically made entry (e.g. one Steam interface method); returns its stub
g32 hfn_stub(struct hfn *f)
{
	os_unfair_lock_lock(&tlock);
	g32 a = bind_entry(f);
	os_unfair_lock_unlock(&tlock);
	return a;
}

// CoreGraphics types change size between i386 and x86_64 (CGFloat is float on
// i386, double here). Codes, in arguments and returns:
//   g CGFloat   P CGPoint/CGSize (2 floats)   R CGRect (4)   A CGAffineTransform (6)
//   N CFRange (two CFIndex: 4 bytes each on i386, 8 here; rax:rdx as a return)
// Pointer arguments whose pointee changes size, copied in and back out:
//   r CGRect * (HIRect *)   O object out-pointer (CFURLRef *): result wrapped
//   W pointer to a long-sized count (ItemCount *, Size *, CFIndex *)
// P travels in two SSE registers on the host; R and A go through memory
// (on the stack as arguments, through a hidden pointer as returns, which on
// i386 is the first guest argument and is popped by the callee).
static int fp_count(char c) { return c == 'P' ? 2 : c == 'R' ? 4 : c == 'A' ? 6 : 0; }

static void call_with(void *fn, const char *sig, const char *name, uint32_t *a, struct hres *r, void *(*object)(g32))
{
	struct { const char *name, *sig; } hh = { name, sig }, *h = &hh;
	uint64_t ints[6] = {0}, stk[48];
	g32 qslot[4];
	char *qval[4];
	int nq = 0;
	double fps[8] = {0};
	int ni = 0, nf = 0, ns = 0;
	const char *s = h->sig;
	char ret = s[0];
	double hret[6];					// R/A results land here
	struct { char kind; g32 g; union { double rect[4]; void *obj; uint64_t w; } h; } fix[8];
	int nfix = 0;
	g32 gret = 0;
	if (ret == 'R' || ret == 'A') {
		gret = *a++;				// the guest's result block
		ints[ni++] = (uint64_t)(uintptr_t)hret;	// the host's hidden result pointer
		r->flags |= F_POP4;
	}
	for (s += 2; *s; s++) {
		uint64_t v;
		int fp = 0;
		switch (*s) {
		case 'i': v = (uint64_t)(int64_t)(int32_t)*a++; break;
		case 'u': case 'p': v = *a++; break;
		case 'o': v = (uint64_t)(uintptr_t)object(*a++); break;
		case 'B': v = *a++ & 0xff; break;			// bool in a 4-byte slot
		case 'Q':						// char ** out: host writes its own pointer
			if (nq == 4) die("%s: too many string out-params", name);
			qslot[nq] = *a++;
			qval[nq] = NULL;
			v = qslot[nq] ? (uint64_t)(uintptr_t)&qval[nq] : 0;
			nq++;
			break;
		case 'F':						// callback: not bridged, pass NULL
			if (*a) LOG("%s: guest callback %#x not passed to the host\n", name, *a);
			a++; v = 0; break;
		case 'l': v = a[0] | (uint64_t)a[1] << 32; a += 2; break;
		case 'd': memcpy(&v, a, 8); a += 2; fp = 1; break;
		case 'f': v = 0; memcpy(&v, a, 4); a++; fp = 1; break;
		case 'g': { float f; memcpy(&f, a, 4); a++; double d = f; memcpy(&v, &d, 8); fp = 1; break; }
		case 'N': {						// CFRange: two integer registers
			uint64_t lo = (uint64_t)(int64_t)(int32_t)a[0], ln = (uint64_t)(int64_t)(int32_t)a[1];
			a += 2;
			if (ni + 2 <= 6) { ints[ni++] = lo; ints[ni++] = ln; }
			else { stk[ns++] = lo; stk[ns++] = ln; }
			continue;
		}
		case 'r': case 'O': case 'W': {				// converted through a host temporary
			g32 g = *a++;
			if (!g) { v = 0; break; }
			if (nfix == 8) die("%s: too many converted pointers", name);
			fix[nfix].kind = *s;
			fix[nfix].g = g;
			if (*s == 'r') { const float *f = G2H(g); for (int k = 0; k < 4; k++) fix[nfix].h.rect[k] = f[k]; }
			else if (*s == 'O') fix[nfix].h.obj = NULL;
			else fix[nfix].h.w = *(uint32_t *)G2H(g);
			v = (uint64_t)(uintptr_t)&fix[nfix].h;
			nfix++;
			break;
		}
		case 'P': case 'R': case 'A': {
			int n = fp_count(*s);
			double d[6];
			for (int k = 0; k < n; k++) { float f; memcpy(&f, a++, 4); d[k] = f; }
			if (*s == 'P' && nf + 2 <= 8) { fps[nf++] = d[0]; fps[nf++] = d[1]; }
			else for (int k = 0; k < n; k++) memcpy(&stk[ns++], &d[k], 8);	// in memory, in order
			continue;
		}
		default: die("bad sig %s for %s", h->sig, h->name);
		}
		if (fp && nf < 8) memcpy(&fps[nf++], &v, 8);
		else if (!fp && ni < 6) ints[ni++] = v;
		else stk[ns++] = v;
	}
	double x[3] = { 0, 0, 0 };				// xmm0, xmm1, rdx
	uint64_t rax = host_invoke(fn, ints, fps, stk, ns, x);
	for (int i = 0; i < nq; i++)
		if (qslot[i]) *(g32 *)G2H(qslot[i]) = qval[i] ? gstrdup(qval[i]) : 0;	// guest copy; leaks a little
	for (int i = 0; i < nfix; i++) {
		if (fix[i].kind == 'r') { float *f = G2H(fix[i].g); for (int k = 0; k < 4; k++) f[k] = (float)fix[i].h.rect[k]; }
		else if (fix[i].kind == 'O') *(g32 *)G2H(fix[i].g) = hobj_wrap(fix[i].h.obj);
		else *(uint32_t *)G2H(fix[i].g) = (uint32_t)fix[i].h.w;
	}
	switch (ret) {
	case 'v': break;
	case 'i': case 'u': r->rax = (uint32_t)rax; break;
	case 'p':
		if (rax >> 32) die("%s returned a high pointer %#llx", h->name, (unsigned long long)rax);
		r->rax = rax;
		break;
	case 'l': r->rax = rax; break;
	case 'o': r->rax = hobj_wrap((void *)(uintptr_t)rax); break;
	case 'b': r->rax = rax & 0xff; break;	// GLboolean / Boolean: junk above the low byte
	case 'h': r->rax = rax; break;		// raw host pointer, the caller converts it
	case 'S': r->rax = rax ? guest_cstr((const char *)(uintptr_t)rax) : 0; break;
	case 'd': r->st0 = x[0]; r->flags |= F_ST0; break;
	case 'f': { float f; memcpy(&f, &x[0], 4); r->st0 = f; r->flags |= F_ST0; break; }
	case 'g': r->st0 = x[0]; r->flags |= F_ST0; break;	// x87 st(0) holds it at any width
	case 'P': { float f[2] = { (float)x[0], (float)x[1] }; memcpy(&r->rax, f, 8); break; }	// eax:edx
	case 'N': { uint64_t hi; memcpy(&hi, &x[2], 8); r->rax = (uint32_t)rax | (uint64_t)(uint32_t)hi << 32; break; }
	case 'R': case 'A': {
		float *g = G2H(gret);
		for (int k = 0; k < fp_count(ret); k++) g[k] = (float)hret[k];
		r->rax = gret;
		break;
	}
	default: die("bad return sig %s for %s", h->sig, h->name);
	}
}

void call_sig(void *fn, const char *sig, const char *name, uint32_t *a, struct hres *r) { call_with(fn, sig, name, a, r, hobj_unwrap); }

int trace_calls;

// MAC32_TRACE=sub1,sub2: with -t, only trace calls whose name contains one of them
int trace_match(const char *name)
{
	static char *filters[16];
	static int nf = -1;
	if (nf < 0) {
		nf = 0;
		const char *e = getenv("MAC32_TRACE");
		if (e) {
			char *c = strdup(e), *t;
			while ((t = strsep(&c, ",")) && nf < 16) if (*t) filters[nf++] = t;
		}
	}
	if (!nf) return 1;
	for (int i = 0; i < nf; i++) if (strstr(name, filters[i])) return 1;
	return 0;
}

// the last host calls of each thread, printed by the crash handler
__thread struct thread_calls thread_calls;
void print_recent_calls(void)
{
	fprintf(stderr, "  last host calls on this thread (oldest first):\n   ");
	struct thread_calls *t = &thread_calls;
	for (uint32_t i = t->n > RECENT_CALLS ? t->n - RECENT_CALLS : 0; i < t->n; i++)
		fprintf(stderr, " %s", table[t->idx[i % RECENT_CALLS]]->name);
	fprintf(stderr, "\n");
}

// OpenGL with no context current on this thread. Old NSOpenGLView made its
// context current whenever it drew, and it stayed current, so programs (Celestia)
// make it current on one thread and draw from another. Stand in with the
// context the program last made current. It is retained: a program can still
// call OpenGL after it lets go of its context (Portal and Half-Life 2 on quit).
static _Atomic(CGLContextObj) gl_last_context;
void gl_note_context(void *c)
{
	if (c == atomic_load(&gl_last_context)) return;
	if (c) CGLRetainContext(c);
	CGLContextObj old = atomic_exchange(&gl_last_context, (CGLContextObj)c);
	if (old) CGLReleaseContext(old);
}
static void gl_adopt_context(const char *name)
{
	static int said;
	if (!said++) LOG("%s with no current OpenGL context: using the last one made current\n", name);
	CGLSetCurrentContext(gl_last_context);
}

static inline __attribute__((always_inline)) void dispatch(struct hfn *h, uint32_t *args, struct hres *r, int share_errno)
{
	uint32_t idx = h->idx;
	if (h->gl && gl_last_context && !CGLGetCurrentContext()) gl_adopt_context(h->name);
	struct thread_calls *t = &thread_calls;
	t->idx[t->n++ % RECENT_CALLS] = idx;
	if (trace_calls && trace_match(h->name)) fprintf(stderr, "[call] %s\n", h->name);
	// the program may have written its errno, and may look at it again without
	// calling __error()
	int *guest_errno = share_errno ? t->guest_errno : NULL, *host_errno = NULL;
	if (guest_errno) { host_errno = &errno; *host_errno = *guest_errno; }
	switch (h->kind) {
	case 'G': if (h->string) string_call(h, args, r); else if (h->fast) call_fast(h, args, r, hobj_unwrap); else call_sig(h->fn, h->sig, h->name, args, r); break;
	case 'R': ((rawfn)h->fn)(args, r); break;
	case 'M': cur_idx = idx; call_missing(args, r); break;
	case 'C': ((void (*)(struct hfn *, uint32_t *, struct hres *))h->fn)(h, args, r); break;
	default: die("bad host entry %s", h->name);
	}
	if (guest_errno) *guest_errno = *host_errno;
	else if (share_errno && t->guest_errno) *t->guest_errno = errno;	// a callback was the first to use it
}

// The calls that wait, in the order of the names in guest/rtfast.c. If one of them runs
// guest code that calls the host again, that call runs the rest first. The program may have
// written errno since it made these calls, so they leave it as it is.
static const char *const queued_names[] = {
	"_CGLSetCurrentContext", "_glVertexAttribPointer", "_glProgramLocalParameters4fvEXT", "_glProgramEnvParameter4fvARB",
	"_glBindTexture", "_glActiveTexture", "_glBindBuffer", "_glBindProgramARB",
};
#define NQUEUED (sizeof queued_names / sizeof queued_names[0])
static struct hfn *queued[NQUEUED];
void queue_init(void)
{
	for (size_t i = 0; i < NQUEUED; i++) {
		if (!host_lookup(queued_names[i])) die("no host function %s", queued_names[i]);
		queued[i] = hfind(queued_names[i]);
	}
}
void run_queue(struct call_queue *q)
{
	int *host_errno = &errno, kept = *host_errno;
	q->running++;
	while (q->at != q->used) {
		uint32_t *w = &q->w[q->at];
		q->at += 1 + (w[0] >> 8);
		struct hres r = {0};
		dispatch(queued[w[0] & 0xff], w + 1, &r, 0);
	}
	if (!--q->running) q->at = q->used = 0;
	*host_errno = kept;
}

void hostcall_dispatch(uint32_t idx, uint32_t *args, struct hres *r)
{
	struct call_queue *q = waiting_calls();
	if (q) run_queue(q);
	dispatch(table[idx], args, r, 1);
}

void thunks_init(void)
{
	thunks_libc_init();
	thunks_pthread_init();
	thunks_cxx_init();
	thunks_libc2_init();
	thunks_objc_init();
	thunks_apple_init();
	thunks_gl_init();
	thunks_libc3_init();
	thunks_ats_init();
	thunks_steam_init();
	thunks_zlib_init();
	thunks_audio_init();
	thunks_sndmgr_init();
	thunks_openal_init();
	thunks_legacy_crypto_init();
	thunks_cf_streams_init();
	thunks_carbon_menus_init();
	thunks_carbon_windows_init();
	thunks_avmedia_init();
	thunks_file_manager_init();
	thunks_apple_events_init();
	thunks_carbon_alerts_init();
	thunks_opencl_init();
	thunks_apple2_init();
	thunks_legacy_init();
	thunks_cg_init();
	thunks_cf_init();
	thunks_carbon_init();
	thunks_qd_init();
	thunks_qt_init();
}
