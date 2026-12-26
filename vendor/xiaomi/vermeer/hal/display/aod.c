// SPDX-License-Identifier: GPL-2.0-only
/* OS4.0.2 Vermeer. Use the vendor NDK sensor bridge, without polling lux. */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum { LIGHT = 5, PROXIMITY = 8 };
/* N11's seven-byte 0x51 accepts the AOD DBV in its last two bytes.
 * Keep the existing covered token outside the visible DBV range.
 */
enum { COVERED = 3, MIN_DBV = 0x155, MAX_DBV = 0xfff, WINDOW_MS = 250 };

enum { COVER_MS = 500, RETRY_MS = 250, MAX_RETRIES = 3 };

struct ambient {
	unsigned int session, sent, dbv;
	bool near;
	float sum;
	unsigned int count;
	int64_t deadline, cover_at, retry_at;
	unsigned int retries;
};

/* Board tuning, not a stock lux table. Keep the two DTBO endpoints. */
static unsigned int light_dbv(float lux)
{
	static const struct { unsigned int lux, dbv; } curve[] = {
		{ 0, MIN_DBV }, { 5, 900 }, { 20, 1800 }, { 70, 3000 },
		{ 150, 3700 }, { 300, MAX_DBV },
	};

	for (unsigned int i = 1; i < sizeof(curve) / sizeof(curve[0]); i++) {
		if (lux <= curve[i].lux) {
			float t = (lux - curve[i - 1].lux) / (curve[i].lux - curve[i - 1].lux);

			return curve[i - 1].dbv +
			       (unsigned int)(t * (curve[i].dbv - curve[i - 1].dbv) + 0.5f);
		}
	}
	return MAX_DBV;
}

static unsigned int target(const struct ambient *a)
{
	unsigned int level = a->near ? COVERED : (a->dbv ? a->dbv : MIN_DBV);

	if (level == a->sent)
		return 0;
	if (level > MIN_DBV && level < MAX_DBV &&
	    level + 48 > a->sent && level < a->sent + 48)
		return 0;
	return level;
}

/* Do not depend on a further on-change event to finish a window. */
static unsigned int flush_light(struct ambient *a, int64_t now)
{
	if (!a->count || now < a->deadline)
		return 0;
	a->dbv = light_dbv(a->sum / a->count);
	a->count = 0;
	a->sum = 0;
	return target(a);
}

static unsigned int update(struct ambient *a, int type, float value, int64_t now)
{
	if (!(value >= 0))
		return 0;
	if (type == PROXIMITY) {
		/* Proximity is on-change. A repeated near must not restart the timer. */
		if (value < 1) {
			if (!a->near && !a->cover_at)
				a->cover_at = now + COVER_MS;
			return 0;
		}
		a->cover_at = 0;
		a->near = false;
		return target(a);
	}
	if (type != LIGHT)
		return 0;
	if (a->near || !a->dbv) {
		a->dbv = light_dbv(value);
		a->count = 0;
		a->sum = 0;
		return target(a);
	}
	if (!a->count)
		a->deadline = now + WINDOW_MS;
	a->sum += value > 300 ? 300 : value;
	a->count++;
	return flush_light(a, now);
}

/* A failed Display On can otherwise leave the clock hidden indefinitely
 * when both sensors are stable. Retry the current target, never a saved DBV.
 */
static void write_result(struct ambient *a, unsigned int level, bool ok, int64_t now)
{
	a->sent = ok ? level : 0;
	a->retry_at = 0;
	if (ok || level == COVERED)
		a->retries = 0;
	else if (a->retries < MAX_RETRIES) {
		a->retries++;
		a->retry_at = now + RETRY_MS;
	}
}

static unsigned int expire(struct ambient *a, int64_t now)
{
	unsigned int level = flush_light(a, now);

	if (a->cover_at && now >= a->cover_at) {
		a->cover_at = 0;
		a->near = true;
		level = target(a);
	}
	if (a->retry_at && now >= a->retry_at) {
		a->retry_at = 0;
		level = target(a);
	}
	return level;
}

static int next_timeout(const struct ambient *a, int64_t now)
{
	int64_t next = a->count ? a->deadline : 0;

	if (a->cover_at && (!next || a->cover_at < next))
		next = a->cover_at;
	if (a->retry_at && (!next || a->retry_at < next))
		next = a->retry_at;
	return !next ? -1 : next > now ? next - now : 0;
}

#ifndef HOST_TEST
/* arm64 ASensorEvent and the subset of the Bionic/NDK ABI used here. */
struct event {
	int version, sensor, type, reserved;
	int64_t timestamp;
	float data[16];
	uint32_t flags, padding[3];
};
_Static_assert(sizeof(struct event) == 104, "ASensorEvent");
struct pollfd { int fd; short events, revents; };
extern int open(const char *, int, ...);
extern int close(int);
extern long pread(int, void *, size_t, long);
extern long write(int, const void *, size_t);
extern int poll(struct pollfd *, unsigned int, int);
extern char *strstr(const char *, const char *);
extern int sscanf(const char *, const char *, ...);
extern int snprintf(char *, size_t, const char *, ...);
extern int pthread_create(unsigned long *, const void *, void *(*)(void *), void *);
extern void _exit(int) __attribute__((noreturn));
extern void configure(size_t, bool) __asm__("_ZN7android8hardware22configureRpcThreadpoolEmb");
extern void join(void) __asm__("_ZN7android8hardware17joinRpcThreadpoolEv");
extern void *ALooper_prepare(int);
extern int ALooper_pollOnce(int, int *, int *, void **);
extern void ALooper_wake(void *);
extern void *ASensorManager_getInstance(void);
extern const void *ASensorManager_getDefaultSensor(void *, int);
extern void *ASensorManager_createEventQueue(void *, void *, int, int (*)(int, int, void *), void *);
extern int ASensorManager_destroyEventQueue(void *, void *);
extern int ASensorEventQueue_registerSensor(void *, const void *, int, int);
extern int ASensorEventQueue_disableSensor(void *, const void *);
extern long ASensorEventQueue_getEvents(void *, struct event *, size_t);

#define PANEL "/sys/class/mi_display/disp-DSI-0/"
static _Atomic unsigned int generation;
static _Atomic bool stopping;
static struct ambient state;
static void *queue;

static void *watch_panel(void *looper)
{
	struct pollfd p = { .fd = open(PANEL "doze_state", 0), .events = 2 /* POLLPRI */ };

	for (;;) {
		char buf[256];
		long n = pread(p.fd, buf, sizeof(buf) - 1, 0);
		unsigned int session;

		if (n <= 0)
			break;
		buf[n] = 0;
		char *field = strstr(buf, "session=");
		if (!field || sscanf(field, "session=%u", &session) != 1)
			break;
		generation = session;
		ALooper_wake(looper);
		if (poll(&p, 1, -1) < 1 || !(p.revents & 2))
			break;
	}
	stopping = true;
	ALooper_wake(looper);
	return NULL;
}

struct timespec { long sec, nsec; };
extern int clock_gettime(int, struct timespec *);

static int64_t now_ms(void)
{
	struct timespec t;

	if (clock_gettime(1 /* CLOCK_MONOTONIC */, &t)) {
		stopping = true;
		return 0;
	}
	return t.sec * 1000 + t.nsec / 1000000;
}

static void apply_level(unsigned int level)
{
	char buf[48];

	if (!level || generation != state.session)
		return;
	int len = snprintf(buf, sizeof(buf), "ambient %u %u\n", state.session, level);
	int out = open(PANEL "doze_brightness", 1);
	if (out < 0) {
		stopping = true;
		return;
	}
	long written = write(out, buf, len);
	close(out);
	write_result(&state, level, written == len, now_ms());
}

static int samples(int fd, int events, void *data)
{
	struct event ev;

	while (!stopping && ASensorEventQueue_getEvents(queue, &ev, 1) == 1)
		apply_level(update(&state, ev.type, ev.data[0], now_ms()));
	return 1;
}

/* A dead HIDL client can leave a framework subscription behind. */
static void unsubscribe(void *manager, const void *light, const void *prox)
{
	if (!queue)
		return;
	ASensorEventQueue_disableSensor(queue, light);
	ASensorEventQueue_disableSensor(queue, prox);
	ASensorManager_destroyEventQueue(manager, queue);
	queue = NULL;
}

static void *control(void *unused)
{
	void *looper = ALooper_prepare(0);
	void *manager = ASensorManager_getInstance();
	unsigned long thread;

	if (!manager || !looper)
		_exit(1);
	const void *light = ASensorManager_getDefaultSensor(manager, LIGHT);
	const void *prox = ASensorManager_getDefaultSensor(manager, PROXIMITY);
	if (!light || !prox || pthread_create(&thread, NULL, watch_panel, looper))
		_exit(1);
	while (!stopping) {
		unsigned int session = generation;

		if (state.session != session) {
			unsubscribe(manager, light, prox);
			state = (struct ambient){ .session = session };
			if (session & 1) {
				queue = ASensorManager_createEventQueue(manager, looper, 0, samples, NULL);
				if (!queue || ASensorEventQueue_registerSensor(queue, light, 200000, 0) ||
				    ASensorEventQueue_registerSensor(queue, prox, 200000, 0))
					break;
			}
		}
		apply_level(expire(&state, now_ms()));
		int timeout = next_timeout(&state, now_ms());

		if (stopping || ALooper_pollOnce(timeout, NULL, NULL, NULL) == -4)
			break;
	}
	unsubscribe(manager, light, prox);
	_exit(1);
}

static int run(int argc, char **argv, char **env)
{
	unsigned long thread;

	configure(2, true);
	if (pthread_create(&thread, NULL, control, NULL))
		return 1;
	join();
	return 1;
}

/* No constructors or destructors. Let Bionic initialize the main thread. */
extern void __libc_init(void *, void *, typeof(run) *, const void *);
static void start(void *args) __attribute__((used));
static void start(void *args)
{
	static void *const arrays[4];

	__libc_init(args, NULL, run, arrays);
}
__asm__(".text\n.global _start\n_start:\nmov x0, sp\nb start");
#endif
