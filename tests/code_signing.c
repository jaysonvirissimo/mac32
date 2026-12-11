// Code signing queries: requirement strings are parsed, the running code
// has an identity, and a requirement it cannot meet is reported as an error,
// not a crash.
extern const void *CFStringCreateWithCString(const void *, const char *, unsigned);
extern void CFRelease(const void *);
extern long SecRequirementCreateWithString(const void *text, unsigned long flags, void **requirement);
extern long SecCodeCopySelf(unsigned long flags, void **code);
extern long SecCodeCheckValidity(void *code, unsigned long flags, void *requirement);

enum { kCFStringEncodingUTF8 = 0x08000100 };

int main(void)
{
	void *self = 0;
	if (SecCodeCopySelf(0, &self) || !self) return 1;

	const void *text = CFStringCreateWithCString(0, "identifier \"org.example.not-this-program\" and anchor apple",
		kCFStringEncodingUTF8);
	void *requirement = 0;
	if (SecRequirementCreateWithString(text, 0, &requirement) || !requirement) return 2;

	const void *nonsense = CFStringCreateWithCString(0, "this is not a requirement (", kCFStringEncodingUTF8);
	void *none = 0;
	if (!SecRequirementCreateWithString(nonsense, 0, &none) || none) return 3;

	// not signed by Apple under that name: an error status comes back
	if (!SecCodeCheckValidity(self, 0, requirement)) return 4;

	CFRelease(requirement); CFRelease(self); CFRelease(text); CFRelease(nonsense);
	return 0;
}
