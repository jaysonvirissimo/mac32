// 32-bit versions of system calls that do almost nothing on the host. A host
// call costs two mode switches under Rosetta (about 110 ns); these run in
// guest code instead. The loader binds a program's imports of these names
// here (guest_preferred in src/macho.c; MAC32_HOSTCALLS=1 turns that off).
// Each falls back to the host version (_mac32_host_...) when it cannot
// answer by itself.

typedef unsigned long size_t;

// ---- threads -------------------------------------------------------------------
// 32-bit code reaches the host's thread data through %gs. A guest key is twice
// a host key (src/pthread.c), so its value is at %gs:4*key, where inline i386
// code also looks. mac32_guest_keys has a 1 for each key the program holds.
#define KEY_LIMIT 2048
extern unsigned mac32_identity_offset;
extern unsigned char *mac32_guest_keys;

static inline unsigned read_slot(unsigned offset)
{
	unsigned v;
	__asm__ volatile("movl %%gs:(%1), %0" : "=r"(v) : "r"(offset) : "memory");
	return v;
}

static inline void write_slot(unsigned offset, unsigned v)
{
	__asm__ volatile("movl %0, %%gs:(%1)" : : "r"(v), "r"(offset) : "memory");
}

static inline int valid_key(unsigned key)
{
	return key < KEY_LIMIT && __atomic_load_n(&mac32_guest_keys[key], __ATOMIC_ACQUIRE);
}

unsigned mac32_host_pthread_self(void);
void *mac32_host_pthread_getspecific(unsigned key);
int mac32_host_pthread_setspecific(unsigned key, const void *value);

unsigned mac32_guest_pthread_self(void)
{
	unsigned self = read_slot(mac32_identity_offset);
	return self ? self : mac32_host_pthread_self();
}

// a pthread_t is a guest thread record whose first 8 bytes are the host thread
int mac32_guest_pthread_equal(unsigned a, unsigned b)
{
	if (a == b) return 1;
	if (!a || !b) return 0;
	return *(const unsigned long long *)a == *(const unsigned long long *)b;
}

void *mac32_guest_pthread_getspecific(unsigned key)
{
	if (valid_key(key)) return (void *)read_slot(key * 4);
	return mac32_host_pthread_getspecific(key);
}

int mac32_guest_pthread_setspecific(unsigned key, const void *value)
{
	if (valid_key(key)) {
		write_slot(key * 4, (unsigned)value);
		return 0;
	}
	return mac32_host_pthread_setspecific(key, value);
}

// ---- the OpenGL context lock ----------------------------------------------------
// CGLLockContext is a recursive lock, and some programs take it again many
// times while they hold it (Deus Ex: Human Revolution: 5 of 6 times). Only the
// outer lock and unlock of a context go to the host. The thread's slot holds
// the context (low word) and how often this thread has locked it (high word).
// While it holds one context, locks of another all go to the host.
// An unlock that does not come here (-[NSOpenGLContext unlock], dlsym) first gives
// the host the full depth (cgl_lock_to_host in src/pthread.c). A new context always
// has a new handle, so a slot left by a destroyed one never matches it; that thread's
// locks then all go to the host.
extern unsigned mac32_lock_offset;
int mac32_host_CGLLockContext(unsigned context);
int mac32_host_CGLUnlockContext(unsigned context);

int mac32_guest_CGLLockContext(unsigned context)
{
	unsigned off = mac32_lock_offset, depth = read_slot(off + 4);
	if (depth && read_slot(off) == context) { write_slot(off + 4, depth + 1); return 0; }
	int err = mac32_host_CGLLockContext(context);
	if (!err && !depth) { write_slot(off, context); write_slot(off + 4, 1); }
	return err;
}

int mac32_guest_CGLUnlockContext(unsigned context)
{
	unsigned off = mac32_lock_offset, depth = read_slot(off + 4);
	if (!depth || read_slot(off) != context) return mac32_host_CGLUnlockContext(context);
	if (depth > 1) { write_slot(off + 4, depth - 1); return 0; }
	int err = mac32_host_CGLUnlockContext(context);
	if (!err) { write_slot(off, 0); write_slot(off + 4, 0); }
	return err;
}

// ---- calls that wait for the next one -----------------------------------------------
// OpenGL programs make many small calls that return nothing. Each would cost two mode
// switches, so they wait in a queue of the thread, and the next call that goes to the
// host runs them first, in order (run_queue in src/thunks.c). The host also runs them when
// a callback returns to it. So no host code can see that a call has waited. Values that a
// call points to are copied here. A call that does not fit goes to the host by itself.
// MAC32_GL_QUEUE=1 does this for CGLSetCurrentContext only, 0 for none.
// The layout and the order of the names are in src/thunks.h too.
#define QUEUE_WORDS 2044
struct call_queue { unsigned used, at, running, pad, w[QUEUE_WORDS]; };
enum { Q_CGLSetCurrentContext, Q_glVertexAttribPointer, Q_glProgramLocalParameters4fvEXT, Q_glProgramEnvParameter4fvARB,
       Q_glBindTexture, Q_glActiveTexture, Q_glBindBuffer, Q_glBindProgramARB };
extern unsigned mac32_queue_offset;
struct call_queue *mac32_host_new_call_queue(void);

// room for a call with n words of arguments and values, 0 if there is none
static inline unsigned *queue_call(unsigned what, unsigned n)
{
	struct call_queue *q = (struct call_queue *)read_slot(mac32_queue_offset);
	if (!q) q = mac32_host_new_call_queue();
	unsigned at = q->used;
	if (n >= QUEUE_WORDS - at) return 0;
	q->w[at] = what | n << 8;
	q->used = at + 1 + n;
	return &q->w[at + 1];
}

// Only to clear the context, or to set the one this thread has locked: that cannot fail.
int mac32_host_CGLSetCurrentContext(unsigned context);
int mac32_guest_CGLSetCurrentContext(unsigned context)
{
	unsigned off = mac32_lock_offset, *a;
	if (context && !(read_slot(off + 4) && read_slot(off) == context)) return mac32_host_CGLSetCurrentContext(context);
	if (!(a = queue_call(Q_CGLSetCurrentContext, 1))) return mac32_host_CGLSetCurrentContext(context);
	a[0] = context;
	return 0;
}

#define QUEUED1(name) \
void mac32_host_##name(unsigned x); \
void mac32_guest_##name(unsigned x) \
{ \
	unsigned *a = queue_call(Q_##name, 1); \
	if (!a) { mac32_host_##name(x); return; } \
	a[0] = x; \
}
#define QUEUED2(name) \
void mac32_host_##name(unsigned x, unsigned y); \
void mac32_guest_##name(unsigned x, unsigned y) \
{ \
	unsigned *a = queue_call(Q_##name, 2); \
	if (!a) { mac32_host_##name(x, y); return; } \
	a[0] = x; a[1] = y; \
}
QUEUED1(glActiveTexture)
QUEUED2(glBindTexture)
QUEUED2(glBindBuffer)
QUEUED2(glBindProgramARB)

void mac32_host_glVertexAttribPointer(unsigned index, int size, unsigned type, unsigned normalized, int stride, unsigned p);
void mac32_guest_glVertexAttribPointer(unsigned index, int size, unsigned type, unsigned normalized, int stride, unsigned p)
{
	unsigned *a = queue_call(Q_glVertexAttribPointer, 6);
	if (!a) { mac32_host_glVertexAttribPointer(index, size, type, normalized, stride, p); return; }
	a[0] = index; a[1] = (unsigned)size; a[2] = type; a[3] = normalized; a[4] = (unsigned)stride; a[5] = p;
}

void mac32_host_glProgramEnvParameter4fvARB(unsigned target, unsigned index, const unsigned *v);
void mac32_guest_glProgramEnvParameter4fvARB(unsigned target, unsigned index, const unsigned *v)
{
	unsigned *a = v ? queue_call(Q_glProgramEnvParameter4fvARB, 3 + 4) : 0;
	if (!a) { mac32_host_glProgramEnvParameter4fvARB(target, index, v); return; }
	a[0] = target; a[1] = index; a[2] = (unsigned)&a[3];
	for (int i = 0; i < 4; i++) a[3 + i] = v[i];
}

void *mac32_guest_memcpy(void *d, const void *s, size_t n);
void mac32_host_glProgramLocalParameters4fvEXT(unsigned target, unsigned index, int count, const unsigned *v);
void mac32_guest_glProgramLocalParameters4fvEXT(unsigned target, unsigned index, int count, const unsigned *v)
{
	unsigned *a = v && count > 0 && count <= 64 ? queue_call(Q_glProgramLocalParameters4fvEXT, 4 + 4 * (unsigned)count) : 0;
	if (!a) { mac32_host_glProgramLocalParameters4fvEXT(target, index, count, v); return; }
	a[0] = target; a[1] = index; a[2] = (unsigned)count; a[3] = (unsigned)&a[4];
	mac32_guest_memcpy(&a[4], v, 16 * (unsigned)count);
}

// ---- string lengths -----------------------------------------------------------------
// The host keeps the length of the strings that the program made in their handles
// (hobj_wrap in src/objc.m): 1 more than the length, 0 if the host must be asked.
extern int __CFConstantStringClassReference[];
int mac32_host_CFStringGetLength(const unsigned *s);

int mac32_guest_CFStringGetLength(const unsigned *s)
{
	if (s && s[1] == 0x4a424f48) {
		unsigned length = *(const volatile unsigned *)&s[2];
		if (length) return (int)length - 1;
	} else if (s && s[0] == (unsigned)__CFConstantStringClassReference && s[1] == 0x7c8) {
		return (int)s[3];				// CFSTR("..."), plain ASCII
	}
	return mac32_host_CFStringGetLength(s);
}

// ---- string comparisons -----------------------------------------------------------
// A string's handle can also have a copy of its characters, if they are all ASCII
// (hobj_keep_text in src/objc.m). The host makes it when it compares the string, so the
// first comparison of a string goes there. Options other than kCFCompareCaseInsensitive go
// there too: the rest depend on the locale or on rules for characters outside ASCII.
int mac32_host_CFStringCompareWithOptions(const unsigned *a, const unsigned *b, int at, int count, unsigned options);

static inline const unsigned char *ascii_text(const unsigned *s, unsigned *length)
{
	if (!s) return 0;
	if (s[1] == 0x4a424f48) {
		unsigned text = *(const volatile unsigned *)&s[4], known = *(const volatile unsigned *)&s[2];
		if (text <= 1 || !known) return 0;	// 1: not ASCII, or too long
		*length = known - 1;
		return (const unsigned char *)text;
	}
	if (s[0] != (unsigned)__CFConstantStringClassReference || s[1] != 0x7c8) return 0;
	*length = s[3];
	return (const unsigned char *)s[2];
}

static inline unsigned lower(unsigned c) { return c - 'A' < 26 ? c + 32 : c; }

int mac32_guest_CFStringCompareWithOptions(const unsigned *a, const unsigned *b, int at, int count, unsigned options)
{
	unsigned na, nb;
	const unsigned char *x, *y;
	if (options > 1 || !(x = ascii_text(a, &na)) || !(y = ascii_text(b, &nb)) ||
	    (unsigned)at > na || (unsigned)count > na - (unsigned)at)
		return mac32_host_CFStringCompareWithOptions(a, b, at, count, options);
	x += at;
	na = (unsigned)count;
	unsigned n = na < nb ? na : nb;
	for (unsigned i = 0; i < n; i++) {
		unsigned c = x[i], d = y[i];
		if (c == d) continue;
		if (options) {
			c = lower(c);
			d = lower(d);
			if (c == d) continue;
		}
		return c < d ? -1 : 1;
	}
	return na == nb ? 0 : na < nb ? -1 : 1;
}

// ---- memory ----------------------------------------------------------------------
// 16-byte SSE2 loads and stores (every Intel Mac has SSE2). rep movsb is slow
// under Rosetta (about 0.4 ns a byte), so it is not used. Measured against the
// host versions from 16 bytes to 8 MB, these are faster at every size, so no
// size goes to the host.
// -fno-builtin keeps the compiler from turning these loops into calls to
// themselves.
#include <emmintrin.h>
typedef unsigned __attribute__((may_alias, aligned(1))) word;
typedef unsigned char u8;

static inline void copy_up(u8 *d, const u8 *s, size_t n)
{
	for (; n >= 16; d += 16, s += 16, n -= 16)
		_mm_storeu_si128((__m128i *)d, _mm_loadu_si128((const __m128i *)s));
	for (; n >= 4; d += 4, s += 4, n -= 4) *(word *)d = *(const word *)s;
	for (; n; n--) *d++ = *s++;
}

void *mac32_guest_memcpy(void *d, const void *s, size_t n)
{
	copy_up(d, s, n);
	return d;
}

void *mac32_guest_memmove(void *d, const void *s, size_t n)
{
	u8 *dp = d;
	const u8 *sp = s;
	if (dp == sp || (size_t)dp - (size_t)sp >= n) { copy_up(dp, sp, n); return d; }	// forward is safe
	dp += n; sp += n;					// d above s, overlapping: from the end
	for (; n >= 16; n -= 16) { dp -= 16; sp -= 16; _mm_storeu_si128((__m128i *)dp, _mm_loadu_si128((const __m128i *)sp)); }
	for (; n; n--) *--dp = *--sp;
	return d;
}

void *mac32_guest_memset(void *d, int c, size_t n)
{
	u8 *p = d;
	__m128i v = _mm_set1_epi8((char)c);
	for (; n >= 16; p += 16, n -= 16) _mm_storeu_si128((__m128i *)p, v);
	for (; n; n--) *p++ = (u8)c;
	return d;
}

void mac32_guest_bzero(void *d, size_t n) { mac32_guest_memset(d, 0, n); }
void mac32_guest___bzero(void *d, size_t n) { mac32_guest_memset(d, 0, n); }

int mac32_guest_memcmp(const void *a, const void *b, size_t n)
{
	const u8 *p = a, *q = b;
	for (; n >= 16; p += 16, q += 16, n -= 16) {
		unsigned m = (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)p),
									_mm_loadu_si128((const __m128i *)q)));
		if (m != 0xffff) { unsigned i = (unsigned)__builtin_ctz(~m); return p[i] - q[i]; }
	}
	for (; n; p++, q++, n--)
		if (*p != *q) return *p - *q;
	return 0;
}

// the checked versions: a size past the destination goes to the host, which
// reports it the same way as before
void *mac32_host___memcpy_chk(void *d, const void *s, size_t n, size_t dl);
void *mac32_host___memmove_chk(void *d, const void *s, size_t n, size_t dl);
void *mac32_host___memset_chk(void *d, int c, size_t n, size_t dl);

void *mac32_guest___memcpy_chk(void *d, const void *s, size_t n, size_t dl)
{
	return n > dl ? mac32_host___memcpy_chk(d, s, n, dl) : mac32_guest_memcpy(d, s, n);
}
void *mac32_guest___memmove_chk(void *d, const void *s, size_t n, size_t dl)
{
	return n > dl ? mac32_host___memmove_chk(d, s, n, dl) : mac32_guest_memmove(d, s, n);
}
void *mac32_guest___memset_chk(void *d, int c, size_t n, size_t dl)
{
	return n > dl ? mac32_host___memset_chk(d, c, n, dl) : mac32_guest_memset(d, c, n);
}
