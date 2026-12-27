// The local parameters of ARB programs, as the program last sent them. A game can send all
// parameters of a shader before each draw call although few of them are new (Deus Ex: Human
// Revolution: 5.7 MB a frame, 93% the same). OpenGL then copies and passes on all of them.
// Here only the vectors that changed go to OpenGL.
// A copy is used only while one context writes to a program: with the multithreaded engine
// each context has its own queue, so the order of writes from two contexts is not known here.
// The first call after another context wrote goes to OpenGL as it is.
// MAC32_GL_PARAMS=0 sends everything; =check compares copies with OpenGL's values, and stops at a difference.
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#include <emmintrin.h>
#include <os/lock.h>
#include <stdlib.h>
#include <string.h>
#include "thunks.h"
#include "gl_params.h"

enum { VECTORS = 256, BUCKETS = 1024, GAP = 4, ON = 1, OFF, CHECK };
struct prog {
	struct prog *next; void *group; GLuint name; GLenum target;
	CGLContextObj writer;			// the only context that wrote since the values were noted
	unsigned char known[VECTORS];
	float v[VECTORS][4];
};
struct context { struct context *next; CGLContextObj c; void *group; int bound_known[2]; struct prog *bound[2]; GLint max[2]; };	// bound: NULL for program 0
static struct prog *progs[BUCKETS];
static struct context *contexts;
static os_unfair_lock lk = OS_UNFAIR_LOCK_INIT;	// held during OpenGL's calls too: the copy and the queue must have the same order
static int state;
static unsigned calls;

static int mode(void)
{
	if (!state) { const char *e = getenv("MAC32_GL_PARAMS"); state = !e ? ON : !strcmp(e, "0") ? OFF : !strcmp(e, "check") ? CHECK : ON; }
	return state;
}
static int slot(GLenum target) { return target == GL_VERTEX_PROGRAM_ARB ? 0 : target == GL_FRAGMENT_PROGRAM_ARB ? 1 : -1; }

// ---- the lock is held in all of these ----
static struct prog **bucket(void *group, GLuint name) { return &progs[(name ^ (uintptr_t)group >> 6) % BUCKETS]; }
static struct prog *prog(void *group, GLenum target, GLuint name)
{
	struct prog **at = bucket(group, name), *p = *at;
	while (p && (p->name != name || p->group != group || p->target != target)) p = p->next;
	if (p || !(p = calloc(1, sizeof *p))) return p;
	p->group = group; p->name = name; p->target = target; p->next = *at;
	return *at = p;
}
static struct context *current(void)
{
	CGLContextObj c = CGLGetCurrentContext();
	struct context *x = contexts;
	if (!c) return NULL;
	while (x && x->c != c) x = x->next;
	if (x || !(x = calloc(1, sizeof *x))) return x;
	x->c = c; x->group = CGLGetShareGroup(c); x->next = contexts;
	return contexts = x;
}
static struct prog *bound(struct context *x, GLenum target)
{
	int s = slot(target);
	if (!x->bound_known[s]) {
		GLint n = 0;
		glGetProgramivARB(target, GL_PROGRAM_BINDING_ARB, &n);
		x->bound[s] = n ? prog(x->group, target, (GLuint)n) : NULL;
		x->bound_known[s] = 1;
	}
	return x->bound[s];
}
static void forget(struct prog *p) { if (p) memset(p->known, 0, sizeof p->known); }
static void drop(struct prog **at)
{
	struct prog *p = *at;
	for (struct context *x = contexts; x; x = x->next)
		for (int s = 0; s < 2; s++) if (x->bound[s] == p) { x->bound[s] = NULL; x->bound_known[s] = 0; }
	*at = p->next;
	free(p);
}

static int same(const float *a, const float *b)
{
	return _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)a), _mm_loadu_si128((const __m128i *)b))) == 0xffff;
}
// four known vectors at once: most are the same, and one by one took 0.6 ms of a street frame instead of 0.2
static int same4(const unsigned char *known, const float *a, const float *b)
{
	uint32_t k;
	memcpy(&k, known, 4);
	if (k != 0x01010101) return 0;
	__m128i d = _mm_setzero_si128();
	// at -O1 clang keeps the loop without this
	#pragma clang loop unroll(full)
	for (int i = 0; i < 16; i += 4) d = _mm_or_si128(d, _mm_xor_si128(_mm_loadu_si128((const __m128i *)(a + i)), _mm_loadu_si128((const __m128i *)(b + i))));
	return !_mm_cvtsi128_si64(_mm_or_si128(d, _mm_srli_si128(d, 8)));
}
static void check(struct prog *p, GLenum target, GLuint first, GLsizei n)
{
	// OpenGL has to finish its work for each answer: after the first calls, only some
	if (calls++ >= 5000 && calls % 101) return;
	for (GLsizei i = 0; i < n; i++) {
		float real[4];
		if (!p->known[first + i]) continue;
		glGetProgramLocalParameterfvARB(target, first + i, real);
		if (memcmp(real, p->v[first + i], 16)) die("gl_params: program %u vector %u is not what the program sent last", p->name, first + i);
	}
}
static void w_glProgramLocalParameters4fvEXT(GLenum target, GLuint first, GLsizei n, const float *v)
{
	int s = slot(target);
	if (mode() == OFF || s < 0) { glProgramLocalParameters4fvEXT(target, first, n, v); return; }
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	struct prog *p = x ? bound(x, target) : NULL;
	if (p && !x->max[s]) glGetProgramivARB(target, GL_MAX_PROGRAM_LOCAL_PARAMETERS_ARB, &x->max[s]);
	// what OpenGL refuses, or what does not fit here
	if (!p || !v || n <= 0 || first >= VECTORS || n > VECTORS - (GLsizei)first || (GLint)first + n > x->max[s]) {
		forget(p);
		glProgramLocalParameters4fvEXT(target, first, n, v);
		os_unfair_lock_unlock(&lk);
		return;
	}
	if (p->writer != x->c) { forget(p); p->writer = x->c; }
	else if (mode() == CHECK) check(p, target, first, n);
	static int said;
	if (!said && p->known[first]) { said = 1; LOG("program parameters: only the changed ones go to OpenGL\n"); }
	// send each run of changed vectors; a short gap costs less than another call
	GLsizei from = -1, to = -1;
	for (GLsizei i = 0; i < n; i++) {
		while (i + 4 <= n && same4(p->known + first + i, p->v[first + i], v + 4 * i)) i += 4;
		if (i >= n) break;
		if (p->known[first + i] && same(p->v[first + i], v + 4 * i)) continue;
		if (from >= 0 && i - to - 1 > GAP) { glProgramLocalParameters4fvEXT(target, first + from, to - from + 1, v + 4 * from); from = -1; }
		if (from < 0) from = i;
		to = i;
		memcpy(p->v[first + i], v + 4 * i, 16);
		p->known[first + i] = 1;
	}
	if (from >= 0) glProgramLocalParameters4fvEXT(target, first + from, to - from + 1, v + 4 * from);
	os_unfair_lock_unlock(&lk);
}

// ---- the other calls that matter here ----
// a value set in another way, or new program text: send everything next time
static void changed(GLenum target)
{
	if (slot(target) < 0 || mode() == OFF) return;
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	if (x) forget(bound(x, target));
	os_unfair_lock_unlock(&lk);
}
static void w_glProgramLocalParameter4dARB(GLenum t, GLuint i, double a, double b, double c, double d) { changed(t); glProgramLocalParameter4dARB(t, i, a, b, c, d); }
static void w_glProgramLocalParameter4dvARB(GLenum t, GLuint i, const double *v) { changed(t); glProgramLocalParameter4dvARB(t, i, v); }
static void w_glProgramLocalParameter4fARB(GLenum t, GLuint i, float a, float b, float c, float d) { changed(t); glProgramLocalParameter4fARB(t, i, a, b, c, d); }
static void w_glProgramLocalParameter4fvARB(GLenum t, GLuint i, const float *v) { changed(t); glProgramLocalParameter4fvARB(t, i, v); }
static void w_glProgramStringARB(GLenum t, GLenum format, GLsizei n, const void *text) { changed(t); glProgramStringARB(t, format, n, text); }
static void w_glBindProgramARB(GLenum target, GLuint name)
{
	int s = slot(target);
	glBindProgramARB(target, name);
	if (s < 0 || mode() == OFF) return;
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	if (x) {
		// a program of the other kind has the same names: OpenGL refuses to bind it, so ask
		struct prog *other = name ? *bucket(x->group, name) : NULL;
		while (other && (other->name != name || other->group != x->group || other->target == target)) other = other->next;
		x->bound[s] = name && !other ? prog(x->group, target, name) : NULL;
		x->bound_known[s] = !other && (!name || x->bound[s]);
	}
	os_unfair_lock_unlock(&lk);
}
static void w_glDeleteProgramsARB(GLsizei n, const GLuint *names)
{
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	for (GLsizei i = 0; x && names && i < n; i++)
		for (struct prog **at = bucket(x->group, names[i]); *at; )
			if ((*at)->name == names[i] && (*at)->group == x->group) drop(at); else at = &(*at)->next;
	for (struct context *y = contexts; x && y; y = y->next) if (y->group == x->group) y->bound_known[0] = y->bound_known[1] = 0;
	glDeleteProgramsARB(n, names);
	os_unfair_lock_unlock(&lk);
}
static void w_glPopAttrib(void)
{
	glPopAttrib();
	os_unfair_lock_lock(&lk);
	struct context *x = current();
	if (x) x->bound_known[0] = x->bound_known[1] = 0;
	os_unfair_lock_unlock(&lk);
}
// a display list can set parameters where they are not seen here
static void w_glNewList(GLuint list, GLenum how)
{
	os_unfair_lock_lock(&lk);
	if (mode() != OFF) LOG("the program uses display lists: all program parameters go to OpenGL\n");
	state = OFF;
	os_unfair_lock_unlock(&lk);
	glNewList(list, how);
}
// c is new: whatever is here under its address belongs to an old one (src/apple.m)
void gl_params_new_context(void *c, int shared)
{
	void *group = CGLGetShareGroup(c);
	os_unfair_lock_lock(&lk);
	for (struct context **at = &contexts, *x; (x = *at); ) if (x->c == c) { *at = x->next; free(x); } else at = &x->next;
	for (int i = 0; i < BUCKETS; i++)
		for (struct prog **at = &progs[i]; *at; ) {
			if ((*at)->writer == c) (*at)->writer = NULL;
			if (!shared && (*at)->group == group) drop(at); else at = &(*at)->next;
		}
	os_unfair_lock_unlock(&lk);
}

static struct hfn fns[] = {
	G("_glProgramLocalParameters4fvEXT", w_glProgramLocalParameters4fvEXT, "v:uuip"),
	G("_glProgramLocalParameter4dARB", w_glProgramLocalParameter4dARB, "v:uudddd"), G("_glProgramLocalParameter4dvARB", w_glProgramLocalParameter4dvARB, "v:uup"),
	G("_glProgramLocalParameter4fARB", w_glProgramLocalParameter4fARB, "v:uuffff"), G("_glProgramLocalParameter4fvARB", w_glProgramLocalParameter4fvARB, "v:uup"),
	G("_glProgramStringARB", w_glProgramStringARB, "v:uuip"),
	G("_glBindProgramARB", w_glBindProgramARB, "v:uu"), G("_glDeleteProgramsARB", w_glDeleteProgramsARB, "v:ip"),
	G("_glPopAttrib", w_glPopAttrib, "v:"), G("_glNewList", w_glNewList, "v:uu"),
};
void thunks_gl_params_init(void) { REGISTER(fns); }
