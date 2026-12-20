// Repeated checks of the program's own signature. On its own this program is not signed:
// every check must fail. "make run" also puts it in a signed bundle (build/CodeCheck.app);
// there it changes a signed file, and the checks must notice that at once.
typedef unsigned long size_t;
extern int SecRequirementCreateWithString(const void *text, unsigned flags, void **requirement);
extern int SecCodeCopySelf(unsigned flags, void **code);
extern int SecCodeCheckValidity(void *code, unsigned flags, void *requirement);
extern const void *CFStringCreateWithCString(const void *, const char *, unsigned);
extern void CFRelease(const void *);
extern int _NSGetExecutablePath(char *buf, unsigned *size);
extern char *strstr(const char *, const char *);
extern char *strcpy(char *, const char *);
extern int open(const char *, int, ...);
extern int close(int);
extern long write(int, const void *, size_t);
extern int usleep(unsigned);
struct timeval { int sec, usec; };
extern int utimes(const char *, const struct timeval [2]);

enum { errSecCSUnsigned = -67062, errSecCSReqFailed = -67050, errSecCSBadResource = -67054 };
static char path[2048];

static int check(void *requirement)	// as DXHR does it: a new code object each time
{
	void *self = 0;
	if (SecCodeCopySelf(0, &self) || !self) return 1;
	int status = SecCodeCheckValidity(self, 0, requirement);
	CFRelease(self);
	return status;
}
static void *rule(const char *text)
{
	void *r = 0;
	return SecRequirementCreateWithString(CFStringCreateWithCString(0, text, 0x08000100), 0, &r) ? 0 : r;
}
static int put(const char *four)	// the same size and the same modification time every time
{
	struct timeval t[2] = { { 1000000000, 0 }, { 1000000000, 0 } };
	int f = open(path, 1);		// O_WRONLY
	if (f < 0) return 1;
	long n = write(f, four, 4);
	close(f);
	return n != 4 || utimes(path, t);
}

int main(void)
{
	unsigned n = sizeof path;
	if (_NSGetExecutablePath(path, &n)) return 1;
	char *in = strstr(path, "/MacOS/");
	if (!in) {
		for (int i = 0; i < 3; i++) if (check(0) != errSecCSUnsigned) return 2;
		return 0;
	}
	strcpy(in, "/Resources/data.txt");
	void *apple = rule("anchor apple"), *name = rule("identifier \"mac32.test.codecheck\"");
	if (!apple || !name) return 3;
	if (put("good")) return 4;
	if (check(0)) return 5;			// in full
	if (check(0)) return 6;			// remembered
	if (check(apple) != errSecCSReqFailed) return 7;	// another requirement: not the same pass
	if (check(apple) != errSecCSReqFailed) return 8;	// a failure stays one
	if (check(name) || check(name)) return 9;
	usleep(500000);				// the checks on the other thread end
	if (check(0)) return 10;
	if (put("evil")) return 11;
	if (check(0) != errSecCSBadResource) return 12;		// noticed at once
	if (check(0) != errSecCSBadResource) return 13;
	if (check(name) != errSecCSBadResource) return 14;
	usleep(500000);
	if (check(0) != errSecCSBadResource) return 15;
	if (put("good")) return 16;
	if (check(0) || check(0)) return 17;
	usleep(500000);
	return check(0) ? 18 : 0;
}
