// Resource Manager lookups by index: a program with no resource fork finds
// nothing (a NULL handle) and can go on to its other sources.
extern char **GetIndResource(unsigned long type, short index);
extern void ReleaseResource(char **handle);

int main(void)
{
	if (GetIndResource('vers', 1)) return 1;
	if (GetIndResource('vers', 2)) return 2;
	ReleaseResource(0);
	return 0;
}
