// glTexSubImage2D with the multithreaded GL engine: the texture must get the pixels that the
// program's memory had during the call, for all glPixelStorei settings, and nothing outside
// them may be read.
typedef unsigned int GLenum, GLuint;
typedef int GLint, GLsizei;
typedef long GLsizeiptr;
typedef unsigned char u8;
extern int printf(const char *, ...);
extern void *memset(void *, int, unsigned long);
extern void *mmap(void *, unsigned long, int, int, int, long long);
extern int mprotect(void *, unsigned long, int);
extern int CGLChoosePixelFormat(const int *, void **, GLint *);
extern int CGLCreateContext(void *, void *, void **);
extern int CGLSetCurrentContext(void *);
extern int CGLEnable(void *, int);
extern GLenum glGetError(void);
extern void glGenTextures(GLsizei, GLuint *);
extern void glBindTexture(GLenum, GLuint);
extern void glTexImage2D(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
extern void glTexSubImage2D(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
extern void glGetTexImage(GLenum, GLint, GLenum, GLenum, void *);
extern void glPixelStorei(GLenum, GLint);
extern void glPixelStoref(GLenum, float);
extern void glGetIntegerv(GLenum, GLint *);
extern void glPushClientAttrib(GLuint);
extern void glPopClientAttrib(void);
extern void glGenBuffers(GLsizei, GLuint *);
extern void glBindBuffer(GLenum, GLuint);
extern void glBufferData(GLenum, GLsizeiptr, const void *, GLenum);
extern void glFinish(void);
enum { TEX = 0x0DE1, RGBA8 = 0x8058, RGBA = 0x1908, RGB = 0x1907, BGRA = 0x80E1, LUMINANCE = 0x1909, UBYTE = 0x1401, REV8888 = 0x8367, US565 = 0x8363,
	SWAP = 0x0CF0, ROW_LENGTH = 0x0CF2, SKIP_ROWS = 0x0CF3, SKIP_PIXELS = 0x0CF4, ALIGN = 0x0CF5, CLIENT_STORAGE = 0x85B2, PIXEL_STORE_BIT = 1,
	UNPACK = 0x88EC, UNPACK_BINDING = 0x88EF, ARRAY = 0x8892, STREAM = 0x88E0, N = 64, PAGE = 4096, ROOM = 64 * PAGE };
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static u8 *room;		// ROOM bytes; the pages before and after cannot be read
static u8 got[N * N * 4];
static GLint rowlen, skiprows, skippixels, align = 4;
static unsigned seed;
static u8 value(unsigned s, int x, int y, int c) { return (u8)((x * 7 + y * 13 + c * 29 + s * 17) ^ (x * y)); }

static void store(void)
{
	glPixelStorei(ROW_LENGTH, rowlen); glPixelStorei(SKIP_ROWS, skiprows); glPixelStorei(SKIP_PIXELS, skippixels); glPixelStorei(ALIGN, align);
}
// write w x h pixels to the edge of the memory (its start or its end), upload them at 3, 5,
// overwrite the memory at once, and compare the whole texture
static int upload(GLenum format, GLenum type, int bytes, int w, int h, int at_end)
{
	int row = ((rowlen ? rowlen : w) * bytes + align - 1) / align * align;
	int first = skiprows * row + skippixels * bytes, size = (h - 1) * row + w * bytes;
	u8 *p = at_end ? room + ROOM - size : room;
	static u8 zero[N * N * 4];
	seed++;
	glPixelStorei(ROW_LENGTH, 0); glPixelStorei(SKIP_ROWS, 0); glPixelStorei(SKIP_PIXELS, 0); glPixelStorei(ALIGN, 4);
	glTexImage2D(TEX, 0, RGBA8, N, N, 0, RGBA, UBYTE, zero);
	store();
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) for (int c = 0; c < bytes; c++) p[y * row + x * bytes + c] = value(seed, x, y, c);
	glTexSubImage2D(TEX, 0, 3, 5, w, h, format, type, p - first);
	memset(room, 0xEE, ROOM);
	GLenum e = glGetError();
	if (e) { printf("error %#x\n", e); return 0; }
	glGetTexImage(TEX, 0, RGBA, UBYTE, got);
	for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
		int in = x >= 3 && x < 3 + w && y >= 5 && y < 5 + h;
		u8 want[4] = { 0 }, *g = got + (y * N + x) * 4;
		if (in) for (int c = 0; c < 4; c++) want[c] = bytes == 1 ? (c == 3 ? 255 : value(seed, x - 3, y - 5, 0)) : bytes == 3 && c == 3 ? 255 : value(seed, x - 3, y - 5, format == BGRA && c < 3 ? 2 - c : c);
		for (int c = 0; c < 4; c++) if (g[c] != want[c]) { printf("pixel %d,%d part %d is %d, not %d (%d x %d, %d bytes, row %d)\n", x, y, c, g[c], want[c], w, h, bytes, row); return 0; }
	}
	return 1;
}
static int all(void)
{
	for (int end = 0; end < 2; end++) {
		CHECK(upload(RGBA, UBYTE, 4, 40, 33, end)); CHECK(upload(BGRA, REV8888, 4, 40, 33, end)); CHECK(upload(BGRA, UBYTE, 4, 1, 1, end));
		CHECK(upload(RGB, UBYTE, 3, 37, 21, end)); CHECK(upload(LUMINANCE, UBYTE, 1, 35, 50, end)); CHECK(upload(RGBA, UBYTE, 4, 61, 59, end));
	}
	return 0;
}
// a row length below the width: the rows overlap, and the last one ends after the last full row.
// A texture of w x h, so that one row can be much longer than the memory of its short row
static int short_rows(int length, int w, int h, int at_end)
{
	static u8 big[4096 * 4 * 4];
	int row = length * 4, size = (h - 1) * row + w * 4;
	u8 *p = at_end ? room + ROOM - size : room;
	GLuint t;
	GLint old;
	glGetIntegerv(0x8069, &old);
	glGenTextures(1, &t); glBindTexture(TEX, t);
	glPixelStorei(ROW_LENGTH, 0); glPixelStorei(SKIP_ROWS, 0); glPixelStorei(SKIP_PIXELS, 0); glPixelStorei(ALIGN, 4);
	glTexImage2D(TEX, 0, RGBA8, w, h, 0, RGBA, UBYTE, 0);
	for (int i = 0; i < size; i++) p[i] = (u8)(i * 7 + (i >> 8) * 3 + 1);
	glPixelStorei(ROW_LENGTH, length);
	glTexSubImage2D(TEX, 0, 0, 0, w, h, RGBA, UBYTE, p);
	CHECK(!glGetError());
	glGetTexImage(TEX, 0, RGBA, UBYTE, big);
	for (int y = 0; y < h; y++) for (int x = 0; x < w * 4; x++) CHECK(big[y * w * 4 + x] == p[y * row + x]);
	store(); glBindTexture(TEX, old);
	return 0;
}
// small and large uploads in turn
static int sizes(void)
{
	static u8 back[512 * 512 * 4];
	static const int side[] = { 8, 256, 16, 512, 128, 300, 8, 512, 64 };
	u8 *p = mmap(0, sizeof back, 3, 0x1002, -1, 0);
	GLuint t;
	GLint old;
	glGetIntegerv(0x8069, &old);
	glGenTextures(1, &t); glBindTexture(TEX, t);
	for (int round = 0; round < 3; round++) for (int k = 0; k < 9; k++) {
		int n = side[k];
		glTexImage2D(TEX, 0, RGBA8, n, n, 0, RGBA, UBYTE, 0);
		for (int i = 0; i < n * n * 4; i++) p[i] = (u8)(i * 5 + (i >> 9) + k + round);
		glTexSubImage2D(TEX, 0, 0, 0, n, n, RGBA, UBYTE, p);
		memset(p, 0xEE, n * n * 4);
		CHECK(!glGetError());
		glGetTexImage(TEX, 0, RGBA, UBYTE, back);
		for (int i = 0; i < n * n * 4; i++) CHECK(back[i] == (u8)(i * 5 + (i >> 9) + k + round));
	}
	glBindTexture(TEX, old);
	return 0;
}
static int context(void *format, void *share, void **c)
{
	GLuint t;
	CHECK(!CGLCreateContext(format, share, c) && !CGLSetCurrentContext(*c) && !CGLEnable(*c, 313));
	glGenTextures(1, &t); glBindTexture(TEX, t);
	return 0;
}

int main(void)
{
	const int legacy[] = { 73, 0 };
	void *format = 0, *a = 0, *b = 0;
	GLint n = 0;
	GLuint mine, names[2];
	room = mmap(0, ROOM + 2 * PAGE, 3, 0x1002, -1, 0);
	mprotect(room, PAGE, 0); room += PAGE; mprotect(room + ROOM, PAGE, 0);
	CHECK(!CGLChoosePixelFormat(legacy, &format, &n) && format);
	CHECK(!context(format, 0, &a));
	CHECK(!all());				// before the program has any buffer
	glGenBuffers(1, &mine);
	glBindBuffer(ARRAY, mine); glBufferData(ARRAY, 100, 0, STREAM);
	CHECK(!all());
	// the layouts
	for (align = 1; align <= 8; align *= 2) {
		rowlen = skiprows = skippixels = 0; CHECK(!all());
		rowlen = 63; CHECK(!all());
		skiprows = 2; skippixels = 5; CHECK(!all());
	}
	align = 4;
	rowlen = skiprows = skippixels = 0; store();
	CHECK(!sizes());
	for (int end = 0; end < 2; end++) { CHECK(!short_rows(20, 40, 4, end)); CHECK(!short_rows(1, 4096, 1, end)); CHECK(!short_rows(63, 64, 2, end)); }
	// a value that GL refuses changes nothing
	rowlen = 62; skiprows = skippixels = 0; store(); glPixelStorei(ROW_LENGTH, -1); glPixelStorei(ALIGN, 3); CHECK(glGetError() == 0x501);
	room[0] = 1;
	for (int i = 0; i < 2 * 62 * 4; i++) room[i] = (u8)i;
	glTexSubImage2D(TEX, 0, 0, 0, 2, 2, RGBA, UBYTE, room);
	glGetTexImage(TEX, 0, RGBA, UBYTE, got);
	CHECK(got[4] == 4 && got[N * 4] == (u8)(62 * 4) && got[N * 4 + 5] == (u8)(63 * 4 + 1));
	rowlen = 0; store(); glPixelStorei(ALIGN, 8); glPixelStorei(ALIGN, 3); CHECK(glGetError() == 0x501);
	for (int i = 0; i < 112 * 8; i++) room[i] = (u8)(i * 3);	// 35 x 3 bytes: rows of 112 at 8, of 105 at 3
	glTexSubImage2D(TEX, 0, 0, 0, 35, 8, RGB, UBYTE, room); CHECK(!glGetError());
	glGetTexImage(TEX, 0, RGBA, UBYTE, got);
	CHECK(got[(7 * N + 34) * 4] == (u8)((7 * 112 + 34 * 3) * 3));
	// glPopClientAttrib puts old values back; glPixelStoref sets them too
	rowlen = skiprows = skippixels = 0; store();
	glPushClientAttrib(PIXEL_STORE_BIT); glPixelStorei(ROW_LENGTH, 50); glPixelStorei(SKIP_ROWS, 1); glPopClientAttrib();
	for (int i = 0; i < 8 * 60 * 4; i++) room[i] = (u8)(i * 3);
	glTexSubImage2D(TEX, 0, 0, 0, 8, 8, RGBA, UBYTE, room);
	glGetTexImage(TEX, 0, RGBA, UBYTE, got);
	CHECK(got[N * 4] == (u8)(32 * 3));
	glPixelStoref(ROW_LENGTH, 10.f);
	glTexSubImage2D(TEX, 0, 0, 0, 8, 8, RGBA, UBYTE, room);
	glGetTexImage(TEX, 0, RGBA, UBYTE, got);
	CHECK(got[N * 4] == (u8)(40 * 3));
	store();
	// the program's own pixel buffer is used, stays bound, and ours is never seen
	glGenBuffers(2, names);
	for (int i = 0; i < 4096; i++) room[i] = (u8)(i * 5 + 1);
	glBindBuffer(UNPACK, names[0]); glBufferData(UNPACK, 4096, room, STREAM);
	glTexSubImage2D(TEX, 0, 0, 0, 8, 8, RGBA, UBYTE, (void *)256);
	glGetIntegerv(UNPACK_BINDING, &n); CHECK(n == (GLint)names[0]);
	glGetTexImage(TEX, 0, RGBA, UBYTE, got); CHECK(got[0] == (u8)(256 * 5 + 1) && got[N * 4] == (u8)((256 + 32) * 5 + 1));
	glBindBuffer(UNPACK, 0);
	CHECK(!all());
	glGetIntegerv(UNPACK_BINDING, &n); CHECK(n == 0);
	glGetIntegerv(0x8894, &n); CHECK(n == (GLint)mine);
	// errors stay the program's own
	glTexSubImage2D(TEX, 0, 60, 60, 8, 8, RGBA, UBYTE, room); CHECK(glGetError() == 0x501);
	glTexSubImage2D(TEX, 0, 0, 0, 8, 8, RGBA, US565, room); CHECK(glGetError() == 0x502);
	glTexSubImage2D(TEX, 0, 0, 0, -1, 8, RGBA, UBYTE, room); CHECK(glGetError() == 0x501);
	glTexSubImage2D(TEX, 0, 0, 0, 0, 0, RGBA, UBYTE, room); CHECK(!glGetError());
	// other contexts have their own settings
	rowlen = 63; store();
	CHECK(!context(format, a, &b)); rowlen = 0; CHECK(!all());
	CGLSetCurrentContext(a);
	for (int i = 0; i < 8 * 63 * 4; i++) room[i] = (u8)(i * 3);
	glTexSubImage2D(TEX, 0, 0, 0, 8, 8, RGBA, UBYTE, room);
	glGetTexImage(TEX, 0, RGBA, UBYTE, got);
	CHECK(got[N * 4] == (u8)(63 * 4 * 3));
	CHECK(!all());
	// GL uses the program's memory as the texture itself: an upload changes both.
	// In a new context, so that the log shows whether these go through a buffer
	CHECK(!context(format, 0, &b)); rowlen = 0; store();
	static u8 other[N * N * 4];
	for (int same = 0; same < 2; same++) for (int on = 0; on < 2; on++) {
		GLuint t;
		u8 *from = same ? room : other;
		glGenTextures(1, &t); glBindTexture(TEX, t);
		for (int i = 0; i < N * N * 4; i++) room[i] = (u8)(i * 7 + 1);
		glPixelStorei(CLIENT_STORAGE, 1);
		glTexImage2D(TEX, 0, RGBA8, N, N, 0, BGRA, REV8888, room);
		glPixelStorei(CLIENT_STORAGE, on);
		for (int i = 0; i < N * N * 4; i++) from[i] = (u8)(i * 11 + same + 2 * on);
		glTexSubImage2D(TEX, 0, 0, 0, N, N, BGRA, REV8888, from);
		glGetTexImage(TEX, 0, BGRA, REV8888, got);
		for (int i = 0; i < N * N * 4; i++) CHECK(got[i] == (u8)(i * 11 + same + 2 * on));
		glFinish();
		for (int i = 0; i < N * N * 4; i++) CHECK(room[i] == (u8)(i * 11 + same + 2 * on));
		glPixelStorei(CLIENT_STORAGE, 0);
		glTexImage2D(TEX, 0, RGBA8, 1, 1, 0, RGBA, UBYTE, 0);	// GL lets go of the memory
		glFinish(); CHECK(!glGetError());
	}
	CHECK(!all());
	CHECK(!glGetError());
	printf("ok\n");
	return 0;
}
