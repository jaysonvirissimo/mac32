// The size that glMapBuffer uses must be that of the buffer which is really bound, also when
// its storage was replaced through another target, and when its name now belongs to a newer
// buffer. Both faults were found by PipeKnight.
typedef unsigned int GLenum, GLuint;
typedef int GLint, GLsizei;
typedef long GLsizeiptr;
extern int printf(const char *, ...);
extern int CGLChoosePixelFormat(const int *, void **, GLint *);
extern int CGLCreateContext(void *, void *, void **);
extern int CGLSetCurrentContext(void *);
extern GLenum glGetError(void);
extern void glGenBuffers(GLsizei, GLuint *);
extern void glDeleteBuffers(GLsizei, const GLuint *);
extern void glBindBuffer(GLenum, GLuint);
extern void glBufferData(GLenum, GLsizeiptr, const void *, GLenum);
extern void glGetBufferParameteriv(GLenum, GLenum, GLint *);
extern void *glMapBuffer(GLenum, GLenum);
extern unsigned char glUnmapBuffer(GLenum);
extern void glGetBufferSubData(GLenum, GLsizeiptr, GLsizeiptr, void *);
extern void glGenVertexArraysAPPLE(GLsizei, GLuint *);
extern void glBindVertexArrayAPPLE(GLuint);
extern void glFinish(void);
enum { ARRAY = 0x8892, ELEMENT = 0x8893, COPY_READ = 0x8F36, COPY_WRITE = 0x8F37, STATIC_DRAW = 0x88E4, READ_WRITE = 0x88BA, BUFFER_SIZE = 0x8764 };

static void *format;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)
#define SIZE(target, size) CHECK(whole(target, size))

// is the buffer this large, and does a write to its last byte arrive?
static int whole(GLenum target, int size)
{
	GLint real = 0;
	unsigned char last = 0, *p;
	static unsigned char seed = 1;
	p = glMapBuffer(target, READ_WRITE);
	if (!p) return 0;
	p[size - 1] = ++seed;
	if (!glUnmapBuffer(target)) return 0;
	glGetBufferSubData(target, size - 1, 1, &last);
	glGetBufferParameteriv(target, BUFFER_SIZE, &real);
	if (real != size || last != seed) printf("size %d (want %d), last byte %d (want %d)\n", real, size, last, seed);
	return real == size && last == seed;
}

int main(void)
{
	const int core[] = { 99, 0x3200, 73, 0 }, legacy[] = { 73, 0 };
	GLint n = 0;
	void *a = 0, *b = 0;
	GLuint v, w, vao;
	// storage replaced through a target that mac32 does not follow
	CHECK(!CGLChoosePixelFormat(core, &format, &n) && format && !CGLCreateContext(format, 0, &a) && !CGLSetCurrentContext(a));
	glGenBuffers(1, &v); glGenBuffers(1, &w);
	glBindBuffer(ARRAY, w); glBufferData(ARRAY, 77, 0, STATIC_DRAW); SIZE(ARRAY, 77);
	glBindBuffer(ARRAY, v); glBufferData(ARRAY, 64, 0, STATIC_DRAW); SIZE(ARRAY, 64);
	glBindBuffer(COPY_WRITE, v); glBufferData(COPY_WRITE, 90000, 0, STATIC_DRAW); SIZE(ARRAY, 90000);
	SIZE(ARRAY, 90000);
	glBindBuffer(COPY_READ, v); glBufferData(COPY_READ, 12, 0, STATIC_DRAW); SIZE(ARRAY, 12);
	glBufferData(ARRAY, 500, 0, STATIC_DRAW); SIZE(ARRAY, 500); SIZE(COPY_READ, 500);
	glBindBuffer(ARRAY, w); SIZE(ARRAY, 77);

	format = 0; a = 0;
	CHECK(!CGLChoosePixelFormat(legacy, &format, &n) && format && !CGLCreateContext(format, 0, &a) && !CGLCreateContext(format, a, &b));
	// another context still has the old buffer of a name
	CGLSetCurrentContext(a);
	glGenBuffers(1, &v);
	glBindBuffer(ARRAY, v); glBufferData(ARRAY, 256, 0, STATIC_DRAW); glFinish();
	CGLSetCurrentContext(b);
	glBindBuffer(ARRAY, v); SIZE(ARRAY, 256); glFinish();
	CGLSetCurrentContext(a);
	glDeleteBuffers(1, &v);
	glBindBuffer(ARRAY, v); glBufferData(ARRAY, 90000, 0, STATIC_DRAW); SIZE(ARRAY, 90000); glFinish();
	CGLSetCurrentContext(b);
	SIZE(ARRAY, 256); SIZE(ARRAY, 256); glFinish();
	// bound by name once more, so that the new buffer's size can be remembered
	CGLSetCurrentContext(a);
	glBindBuffer(ARRAY, 0); glBindBuffer(ARRAY, v); SIZE(ARRAY, 90000); SIZE(ARRAY, 90000); glFinish();
	// each context maps its own buffer, whatever the other one did last
	CGLSetCurrentContext(b); SIZE(ARRAY, 256); glFinish();
	CGLSetCurrentContext(a); SIZE(ARRAY, 90000); glFinish();
	CGLSetCurrentContext(b); glBufferData(ARRAY, 300, 0, STATIC_DRAW); glFinish();
	CGLSetCurrentContext(a); SIZE(ARRAY, 90000); glFinish();
	CGLSetCurrentContext(b); SIZE(ARRAY, 300); glFinish();
	// bound again, the name is the new buffer
	CGLSetCurrentContext(b);
	glBindBuffer(ARRAY, v); SIZE(ARRAY, 90000);

	// one context: a vertex array object keeps the old element buffer
	glGenBuffers(1, &w); glGenVertexArraysAPPLE(1, &vao);
	glBindVertexArrayAPPLE(vao);
	glBindBuffer(ELEMENT, w); glBufferData(ELEMENT, 40, 0, STATIC_DRAW); SIZE(ELEMENT, 40);
	glBindVertexArrayAPPLE(0);
	glDeleteBuffers(1, &w);
	glBindBuffer(ELEMENT, w); glBufferData(ELEMENT, 8000, 0, STATIC_DRAW); SIZE(ELEMENT, 8000);
	glBindVertexArrayAPPLE(vao);
	GLint kept = 0;
	glGetBufferParameteriv(ELEMENT, BUFFER_SIZE, &kept);
	if (!glGetError() && kept) SIZE(ELEMENT, kept);
	glBindVertexArrayAPPLE(0); SIZE(ELEMENT, 8000);
	CHECK(!glGetError());
	return 0;
}
