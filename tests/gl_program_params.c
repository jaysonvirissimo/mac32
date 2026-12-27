// The local parameters of ARB programs: whatever way they are set, and from whatever context,
// OpenGL must have the values that the program sent last.
typedef unsigned int GLenum, GLuint;
typedef int GLint, GLsizei;
extern int printf(const char *, ...);
extern int memcmp(const void *, const void *, unsigned long);
extern void *memset(void *, int, unsigned long);
extern unsigned long strlen(const char *);
extern int CGLChoosePixelFormat(const int *, void **, GLint *), CGLCreateContext(void *, void *, void **), CGLSetCurrentContext(void *), CGLDestroyContext(void *), CGLEnable(void *, int);
extern GLenum glGetError(void);
extern void glFinish(void), glPushAttrib(GLuint), glPopAttrib(void), glNewList(GLuint, GLenum), glEndList(void), glCallList(GLuint);
extern GLuint glGenLists(GLsizei);
extern void glGenProgramsARB(GLsizei, GLuint *), glDeleteProgramsARB(GLsizei, const GLuint *), glBindProgramARB(GLenum, GLuint);
extern void glProgramStringARB(GLenum, GLenum, GLsizei, const void *);
extern void glProgramLocalParameters4fvEXT(GLenum, GLuint, GLsizei, const float *);
extern void glProgramLocalParameter4fvARB(GLenum, GLuint, const float *), glProgramLocalParameter4dvARB(GLenum, GLuint, const double *);
extern void glProgramLocalParameter4fARB(GLenum, GLuint, float, float, float, float), glProgramLocalParameter4dARB(GLenum, GLuint, double, double, double, double);
extern void glGetProgramLocalParameterfvARB(GLenum, GLuint, float *);
enum { VP = 0x8620, FP = 0x8804, ASCII = 0x8875, PROGRAMS = 6, N = 256 };
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static GLuint name[PROGRAMS];
static float want[PROGRAMS][N][4], sent[N][4];
static unsigned rnd = 3;
static unsigned r(void) { rnd = rnd * 1664525 + 1013904223; return rnd >> 8; }
static GLenum kind(int p) { return p < 4 ? VP : FP; }
static void text(int p)
{
	const char *t = p < 4 ? "!!ARBvp1.0\nMOV result.position, program.local[3];\nEND\n" : "!!ARBfp1.0\nMOV result.color, program.local[3];\nEND\n";
	glProgramStringARB(kind(p), ASCII, strlen(t), t);
}
static int right(void)
{
	CHECK(!glGetError());
	for (int p = 0; p < PROGRAMS; p++) {
		glBindProgramARB(kind(p), name[p]);
		for (int i = 0; i < N; i++) {
			float real[4];
			glGetProgramLocalParameterfvARB(kind(p), i, real);
			if (memcmp(real, want[p][i], 16)) { printf("program %d vector %d: %g %g %g %g, not %g %g %g %g\n", p, i, (double)real[0], (double)real[1], (double)real[2], (double)real[3], (double)want[p][i][0], (double)want[p][i][1], (double)want[p][i][2], (double)want[p][i][3]); return 1; }
		}
	}
	return 0;
}
// p is bound: send n vectors from first, of which about 1 in `some` are new
static void set(int p, int first, int n, unsigned some)
{
	for (int i = 0; i < n; i++) for (int c = 0; c < 4; c++) {
		if (r() % some == 0) want[p][first + i][c] = (float)(int)(r() % 2001 - 1000) / 8;
		sent[i][c] = want[p][first + i][c];
	}
	glProgramLocalParameters4fvEXT(kind(p), first, n, sent[0]);
	memset(sent, 0x55, sizeof sent);	// the memory is the program's again
}
static void mix(int rounds)
{
	static const int range[][2] = { { 0, 86 }, { 0, 255 }, { 137, 1 }, { 12, 243 }, { 0, 256 }, { 255, 1 }, { 100, 7 } };
	static const unsigned some[] = { 1, 4, 60, 400, 1000000 };
	while (rounds--) {
		int p = r() % PROGRAMS;
		glBindProgramARB(kind(p), name[p]);
		for (int k = r() % 4; k >= 0; k--) { int q = r() % 7; set(p, range[q][0], range[q][1], some[r() % 5]); }
	}
}
static int renew(int p)		// a new program, most likely with an old name; its values are 0 0 0 1
{
	glGenProgramsARB(1, &name[p]);
	glBindProgramARB(kind(p), name[p]); text(p);
	for (int i = 0; i < N; i++) { want[p][i][0] = want[p][i][1] = want[p][i][2] = 0; want[p][i][3] = 1; }
	return glGetError();
}

int main(void)
{
	const int format[] = { 73, 0 };
	void *f, *a, *b, *c;
	GLint n;
	CHECK(!CGLChoosePixelFormat(format, &f, &n) && f);
	CHECK(!CGLCreateContext(f, 0, &a) && !CGLSetCurrentContext(a) && !CGLEnable(a, 313));
	for (int p = 0; p < PROGRAMS; p++) CHECK(!renew(p));
	CHECK(!right());
	for (int i = 0; i < 40; i++) { mix(25); CHECK(!right()); }
	// one number at every place, in calls that start and end anywhere
	glBindProgramARB(VP, name[0]); set(0, 0, N, 1);
	for (int i = 0; i < N; i++) for (int c = 0; c < 4; c++) {
		int first = i - (i + c) % 6, n;
		if (first < 0) first = 0;
		n = i - first + 1 + c;
		if (n > N - first) n = N - first;
		want[0][i][c] += 1; set(0, first, n, 100000000);
		float real[4];
		glGetProgramLocalParameterfvARB(VP, i, real); CHECK(!memcmp(real, want[0][i], 16));
	}
	CHECK(!right());
	// bits decide, not values: -0 and 0, and values that are not numbers
	glBindProgramARB(VP, name[0]);
	for (int k = 0; k < 4; k++) {
		static const unsigned bits[] = { 0, 0x80000000, 0x7fc00001, 0x7fc00002 };
		for (int i = 0; i < 9; i++) for (int j = 0; j < 4; j++) *(unsigned *)&want[0][i][j] = *(unsigned *)&sent[i][j] = bits[k];
		glProgramLocalParameters4fvEXT(VP, 0, 9, sent[0]);
		CHECK(!right()); glBindProgramARB(VP, name[0]);
	}
	// the calls for one vector
	for (int k = 0; k < 4; k++) {
		int p = k + 1; float *v = want[p][5 + k];
		glBindProgramARB(kind(p), name[p]); set(p, 0, N, 1);
		float before[4] = { v[0], v[1], v[2], v[3] };
		v[0] = 1.5f + k; v[1] = -2; v[2] = 0.25f; v[3] = 9;
		double d[4] = { v[0], v[1], v[2], v[3] };
		if (k == 0) glProgramLocalParameter4fvARB(kind(p), 5 + k, v); else if (k == 1) glProgramLocalParameter4dvARB(kind(p), 5 + k, d);
		else if (k == 2) glProgramLocalParameter4fARB(kind(p), 5 + k, v[0], v[1], v[2], v[3]); else glProgramLocalParameter4dARB(kind(p), 5 + k, d[0], d[1], d[2], d[3]);
		CHECK(!right());
		// back to the value before that call
		glBindProgramARB(kind(p), name[p]);
		for (int j = 0; j < 4; j++) v[j] = before[j];
		set(p, 0, N, 1000000); CHECK(!right());
		glBindProgramARB(kind(p), name[p]); set(p, 0, N, 50); CHECK(!right());
	}
	// new text, and glPopAttrib
	for (int p = 0; p < PROGRAMS; p++) { glBindProgramARB(kind(p), name[p]); text(p); set(p, 0, 90, 300); }
	CHECK(!right());
	glBindProgramARB(VP, name[1]); glPushAttrib(0xfffff); glBindProgramARB(VP, name[2]); set(2, 0, 200, 9); glPopAttrib();
	glGetError(); glBindProgramARB(VP, name[1]); set(1, 0, 200, 9); CHECK(!right());
	// calls that OpenGL refuses change nothing
	glBindProgramARB(VP, name[0]); set(0, 0, N, 1);
	for (int i = 0; i < N; i++) for (int j = 0; j < 4; j++) sent[i][j] = 77;
	glProgramLocalParameters4fvEXT(VP, 0, -1, sent[0]); CHECK(glGetError());
	glProgramLocalParameters4fvEXT(0x1234, 0, 2, sent[0]); CHECK(glGetError());
	glProgramLocalParameters4fvEXT(VP, 100000, 2, sent[0]); CHECK(glGetError());
	glBindProgramARB(FP, name[0]); CHECK(glGetError() == 0x502);	// a vertex program
	CHECK(!right());
	glBindProgramARB(VP, name[0]); set(0, 0, N, 40); CHECK(!right());
	// program 0 has values of its own
	glBindProgramARB(VP, 0); glProgramLocalParameters4fvEXT(VP, 0, 9, sent[0]); glGetError(); CHECK(!right());
	// deleted while bound; the name comes back
	int reused = 0;
	for (int k = 0; k < 6; k++) {
		int p = k % PROGRAMS;
		glBindProgramARB(kind(p), name[p]); set(p, 0, N, 1);
		// the new program gets the values that the old one had, before it has text
		for (int i = 0; i < N; i++) for (int j = 0; j < 4; j++) sent[i][j] = want[p][i][j];
		GLuint old = name[p];
		glDeleteProgramsARB(1, &name[p]); glGenProgramsARB(1, &name[p]); reused += name[p] == old;
		glBindProgramARB(kind(p), name[p]); glProgramLocalParameters4fvEXT(kind(p), 0, N, sent[0]); text(p);
		CHECK(!right()); glBindProgramARB(kind(p), name[p]);
		set(p, 0, 30, 1000000); CHECK(!right()); mix(5); CHECK(!right());
	}
	printf("names used again: %d of 6\n", reused);
	// a second context with the same programs: both write in turn
	CHECK(!CGLCreateContext(f, a, &b));
	for (int i = 0; i < 30; i++) {
		glFinish();
		CHECK(!CGLSetCurrentContext(i & 1 ? a : b)); CGLEnable(i & 1 ? a : b, 313);
		mix(6); CHECK(!right());
	}
	// deleted in one context while bound in the other
	glFinish(); CGLSetCurrentContext(b); glBindProgramARB(VP, name[3]); set(3, 0, N, 1); glFinish();
	CGLSetCurrentContext(a); glBindProgramARB(VP, 0); glDeleteProgramsARB(1, &name[3]); CHECK(!renew(3)); set(3, 0, 20, 1); glFinish();
	CGLSetCurrentContext(b); glBindProgramARB(VP, name[3]); set(3, 0, 40, 3); CHECK(!right()); glFinish();
	// contexts that come and go, with programs of their own under the same names
	for (int i = 0; i < 5; i++) {
		static float keep[PROGRAMS][N][4]; GLuint old[PROGRAMS];
		for (int p = 0; p < PROGRAMS; p++) { old[p] = name[p]; for (int k = 0; k < N; k++) for (int j = 0; j < 4; j++) keep[p][k][j] = want[p][k][j]; }
		CHECK(!CGLCreateContext(f, 0, &c) && !CGLSetCurrentContext(c) && !CGLEnable(c, 313));
		for (int p = 0; p < PROGRAMS; p++) CHECK(!renew(p));
		mix(10); CHECK(!right());
		CGLSetCurrentContext(a); CGLDestroyContext(c);
		for (int p = 0; p < PROGRAMS; p++) { name[p] = old[p]; for (int k = 0; k < N; k++) for (int j = 0; j < 4; j++) want[p][k][j] = keep[p][k][j]; }
		CHECK(!right()); mix(5); CHECK(!right());
	}
	// a display list sets values too
	GLuint list = glGenLists(1);
	glBindProgramARB(VP, name[0]); set(0, 0, N, 1);
	for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) sent[i][j] = 5 + i;
	glNewList(list, 0x1300); glProgramLocalParameters4fvEXT(VP, 2, 4, sent[0]); glEndList();
	int in_list = !glGetError();
	set(0, 0, N, 1); glCallList(list);
	float real[4]; glGetProgramLocalParameterfvARB(VP, 2, real);
	if (in_list && real[0] == 5) for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) want[0][2 + i][j] = 5 + i;
	CHECK(!right()); glBindProgramARB(VP, name[0]); set(0, 0, N, 30); CHECK(!right());
	printf("ok\n");
	return 0;
}
