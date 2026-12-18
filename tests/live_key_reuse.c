// By PipeKnight (GPL-3.0-or-later), from the mac-game-compatibility tests.
// Keep a worker alive across key deletion and recreation on another thread.
// The worker must see a fresh slot while its other key retains its value.
#include <pthread.h>
#include <sched.h>
#include <stdio.h>

static pthread_key_t changing, stable;
static int phase, marker, other;
enum { ROUNDS = 64 };

static void wait_for(int expected)
{
    while (__atomic_load_n(&phase, __ATOMIC_ACQUIRE) != expected)
        sched_yield();
}

static void *worker(void *unused)
{
    int failed = pthread_setspecific(stable, &marker);
    for (int i = 0; i < ROUNDS; ++i) {
        failed |= pthread_setspecific(changing, &other);
        failed |= pthread_getspecific(changing) != &other;
        __atomic_store_n(&phase, 2 * i + 1, __ATOMIC_RELEASE);
        wait_for(2 * i + 2);
        failed |= pthread_getspecific(changing) != NULL;
        failed |= pthread_getspecific(stable) != &marker;
    }
    return failed ? &marker : NULL;
}

int main(void)
{
    pthread_t thread;
    void *result;
    int reused = 0;
    if (pthread_key_create(&changing, NULL) || pthread_key_create(&stable, NULL)) return 1;
    if (pthread_create(&thread, NULL, worker, NULL)) return 2;
    for (int i = 0; i < ROUNDS; ++i) {
        wait_for(2 * i + 1);
        pthread_key_t old = changing;
        if (pthread_key_delete(old) || pthread_key_create(&changing, NULL)) return 3;
        reused += old == changing;
        if (pthread_getspecific(changing) || pthread_getspecific(stable)) return 4;
        if (pthread_setspecific(changing, &marker)) return 5;
        __atomic_store_n(&phase, 2 * i + 2, __ATOMIC_RELEASE);
    }
    if (pthread_join(thread, &result) || result) return 6;
    if (pthread_key_delete(changing) || pthread_key_delete(stable)) return 7;
    printf("same key number: %d/%d\n", reused, ROUNDS);
    return 0;
}
