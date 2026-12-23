// Mouse movement reaches the program's window when another process's window
// covers it. After a notification, macOS gives movement the number of
// Notification Center's window until the next click: AppKit then has no window
// for the event, and mouse-look stopped (Deus Ex: Human Revolution). Movement
// goes to the key window while the program holds the pointer, or while the
// pointer is over that window; clicks do not.
typedef void *WindowRef;
typedef struct { unsigned cls, kind; } EventTypeSpec;
typedef struct { float x, y; } NSPoint;

extern void *NSApplicationLoad(void);
extern int CreateNewWindow(unsigned, unsigned, const short *, WindowRef *);
extern void SelectWindow(WindowRef), DisposeWindow(WindowRef);
extern int MoveWindowStructure(WindowRef, short, short);
extern float *HIGetMousePosition(unsigned, void *, float *);	// returns its last argument
extern int CGAssociateMouseAndMouseCursorPosition(int);
extern void *GetWindowEventTarget(WindowRef);
extern int InstallEventHandler(void *target, void *handler, unsigned long n, const EventTypeSpec *, void *ud, void **ref);
extern unsigned GetEventKind(void *);
extern int GetEventParameter(void *, unsigned name, unsigned type, unsigned *actual, unsigned long size,
	unsigned long *outSize, void *data);
extern long ReceiveNextEvent(unsigned long, const void *, double, unsigned char, void **);
extern void *NSClassFromString(const void *), *sel_registerName(const char *);
extern void *objc_msgSend(void *, void *, ...);
extern void *CFStringCreateWithCString(void *, const char *, unsigned);
extern int printf(const char *, ...);
typedef void *(*MouseEventFn)(void *, void *, unsigned long type, NSPoint, unsigned long flags, double time,
	long window, void *context, long number, long clicks, float pressure);
#define send(o,s) objc_msgSend(o, sel_registerName(s))

// Shift, Control and Option mark this program's events: the real mouse may move too.
#define COCOA_MARK ((1u << 17) | (1u << 18) | (1u << 19))
#define CARBON_MARK 0x1a00
enum { DOWN = 1, MOVED = 5, DRAGGED = 6 };	// the same kinds in Cocoa (left button) and Carbon

static int got[16], wrong_window;
static WindowRef window;
static void *app;

static int on_event(void *call, void *event, void *ud)
{
	(void)call; (void)ud;
	unsigned mods = 0, kind = GetEventKind(event);
	WindowRef w = 0;
	if (GetEventParameter(event, 'kmod', 'magn', 0, 4, 0, &mods) || (mods & CARBON_MARK) != CARBON_MARK) return -9874;
	if (GetEventParameter(event, 'wind', 'wind', 0, 4, 0, &w) || w != window) wrong_window = 1;
	if (kind < 16) got[kind]++;
	return 0;
}
static void *cls(const char *name) { return NSClassFromString(CFStringCreateWithCString(0, name, 0x08000100)); }
static void pump(void)
{
	void *e;
	for (int i = 0; i < 20; i++) ReceiveNextEvent(0, 0, 0.005, 1, &e);
}

// Makes the window active with the pointer inside it or beside it, then posts
// one event that has no window of this process. 1: it reached the handler, 0:
// it did not, -1: the window did not stay active.
static int reaches(int type, int inside)
{
	for (int i = 0; i < 15; i++) {
		float p[2];
		pump();
		if (send(app, "keyWindow") != window) {
			objc_msgSend(app, sel_registerName("activateIgnoringOtherApps:"), 1);
			SelectWindow(window);
			continue;
		}
		if (HIGetMousePosition(1, 0, p) != p) return -1;
		MoveWindowStructure(window, p[0] + (inside ? -150 : 250), p[1] - 100);
		pump();
		NSPoint at = { 10, 10 };
		void *e = ((MouseEventFn)objc_msgSend)(cls("NSEvent"),
			sel_registerName("mouseEventWithType:location:modifierFlags:timestamp:windowNumber:context:eventNumber:clickCount:pressure:"),
			type, at, COCOA_MARK, 0.0, 0, 0, 0, 1, 0.0f);
		got[type] = 0;
		objc_msgSend(app, sel_registerName("postEvent:atStart:"), e, 0);
		pump();
		if (send(app, "keyWindow") == window) return got[type];
	}
	return -1;
}

int main(void)
{
	NSApplicationLoad();
	app = send(cls("NSApplication"), "sharedApplication");
	short rect[] = { 200, 200, 400, 500 };
	if (CreateNewWindow(6, 1u << 9, rect, &window)) return 1;
	EventTypeSpec types[] = { { 'mous', DOWN }, { 'mous', MOVED }, { 'mous', DRAGGED } };
	if (InstallEventHandler(GetWindowEventTarget(window), on_event, 3, types, 0, 0)) return 2;
	SelectWindow(window);

	CGAssociateMouseAndMouseCursorPosition(0);
	int held_moved = reaches(MOVED, 0), held_dragged = reaches(DRAGGED, 0), held_down = reaches(DOWN, 0);
	CGAssociateMouseAndMouseCursorPosition(1);		// always give the pointer back
	int over_moved = reaches(MOVED, 1), over_down = reaches(DOWN, 1), beside_moved = reaches(MOVED, 0);
	printf("held: moved %d dragged %d down %d; free: over the window moved %d down %d, beside it moved %d\n",
		held_moved, held_dragged, held_down, over_moved, over_down, beside_moved);
	if (held_moved != 1) return 3;
	if (held_dragged != 1) return 4;
	if (over_moved != 1) return 5;
	if (beside_moved != 0) return 6;
	if (held_down || over_down) return 7;
	if (wrong_window) return 8;
	DisposeWindow(window);
	return 0;
}
