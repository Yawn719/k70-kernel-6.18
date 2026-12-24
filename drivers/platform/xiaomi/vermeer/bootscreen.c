// SPDX-License-Identifier: GPL-2.0-only
/* Boot and shutdown DRM client for the Vermeer N11 command-mode panel. */
#include <linux/completion.h>
#include <linux/font.h>
#include <linux/reboot.h>
#include <linux/kmsg_dump.h>
#include <linux/ktime.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <generated/utsrelease.h>
#include <linux/vermeer_display.h>
#include <linux/workqueue.h>
#include <drm/drm_client.h>
#include <drm/drm_device.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem.h>

#define WIDTH 1440
#define HEIGHT 3200
#define ROWS 44
#define COLS 52
#define TEXT_COLS 43
#define SCALE 3
#define TIMING_SCALE 2
#define TIMING_COLS 17
#define STATUS_Y 276
#define ROW_Y 332
#define ROW_H 60

enum state { INFO, READY, WARNED, FAILED };

struct boot_line {
	char text[COLS + 1];
	u64 stamp_ns;
	u64 delta_ns;
	bool timed;
	enum state state;
};

struct boot_screen {
	struct drm_client_dev client;
	struct drm_mode_set *set;
	struct drm_client_buffer *front, *back;
	struct delayed_work update;
	struct notifier_block reboot;
	struct kmsg_dump_iter iter;
	struct boot_line lines[ROWS];
	unsigned int count;
	u64 last_stamp_ns;
	u64 clock_s;
	bool have_stamp;
	unsigned long deadline;
	bool dirty;
	bool shutdown;
	bool shutdown_started;
};

/* Never copy arbitrary printk arguments, identifiers or command lines to glass. */
struct milestone {
	const char *message;
	enum state state;
};

static const struct milestone milestones[] = {
	{ "Booting Linux", INFO },
	{ "Boot CPU: AArch64 Processor", INFO },
	{ "Vermeer: using Vermeer board DTB", READY },
	{ "Vermeer: board DTB rejected", FAILED },
	{ "Built 1 zonelists", READY },
	{ "Dentry cache hash table entries", INFO },
	{ "smp: Bringing up secondary CPUs", INFO },
	{ "SMP: Total of 8 processors activated", READY },
	{ "devtmpfs: initialized", READY },
	{ "NET: Registered PF_INET protocol family", READY },
	{ "Unpacking initramfs", INFO },
	{ "Freeing initrd memory", READY },
	{ "Run /init as init process", INFO },
	{ "init: init first stage started", INFO },
	{ "Vermeer: recovery ramdisk", INFO },
	{ "Vermeer: Skyward fstab verified", READY },
	{ "Vermeer: unknown Skyward fstab", WARNED },
	{ "Skyward service files unavailable", WARNED },
	{ "VERMEER FSTAB: EROFS mount failed", FAILED },
	{ "VERMEER FSTAB: label verification failed", FAILED },
	{ "VERMEER FSTAB: userdata writable", READY },
	{ "VERMEER FSTAB: firmware_mnt ready", READY },
	{ "init: init second stage started", INFO },
	{ "Mounted with checkpoint version", READY },
	{ "K70DISP: mi_display", READY },
	{ "init: starting service 'ueventd'", INFO },
	{ "init: starting service 'vold'", INFO },
	{ "init: starting service 'servicemanager'", INFO },
	{ "init: starting service 'zygote'", INFO },
	{ "Vermeer: Skyward firmware mount failed", WARNED },
	{ "Vermeer: missing vendor_boot overlay", FAILED },
	{ "Stopped filesystem", FAILED },
	{ "Buffer I/O error", FAILED },
	{ "init: starting service 'logd'", INFO },
	{ "init: starting service 'hwservicemanager'", INFO },
	{ "init: starting service 'apexd'", INFO },
	{ "init: starting service 'installd'", INFO },
	{ "init: starting service 'surfaceflinger'", INFO },
	{ "init: starting service 'bootanim'", INFO },
	{ "Vermeer: metadata mounted, boot log started", READY },
	{ "K70CONN: vermeer_fw_ready=1", READY },
};

static const struct milestone shutdown_steps[] = {
	{ "Entering shutdown mode", INFO },
	{ "Reboot start", INFO },
	{ "Rebooting into recovery", INFO },
	{ "Ready to unmount apexes", INFO },
	{ "Shutdown snapuserd daemon", INFO },
	{ "sync() before umount took", READY },
	{ "Shutdown /data", INFO },
	{ "Invoking F2FS_IOC_SHUTDOWN", INFO },
	{ "Cannot unmount", WARNED },
	{ "Buffer I/O error", FAILED },
	{ "sync() after umount took", READY },
	{ "Reboot ending, jumping to kernel", READY },
};

static bool shutdown_marker(const char *msg)
{
	return strstr(msg, "init: Entering shutdown mode") ||
	       strstr(msg, "init: Reboot start, reason:");
}

static bool parse_stamp(const char *msg, u64 *ns)
{
	const char *p = msg + 1;
	u64 sec = 0, frac = 0;
	int digits = 0;

	if (msg[0] != '[')
		return false;
	while (*p == ' ')
		p++;
	if (*p < '0' || *p > '9')
		return false;
	while (*p >= '0' && *p <= '9') {
		sec = sec * 10 + (*p - '0');
		p++;
	}
	if (*p != '.')
		return false;
	p++;
	while (*p >= '0' && *p <= '9' && digits < 9) {
		frac = frac * 10 + (*p - '0');
		digits++;
		p++;
	}
	if (!digits || *p != ']')
		return false;
	while (digits++ < 9)
		frac *= 10;
	*ns = sec * NSEC_PER_SEC + frac;
	return true;
}

static bool collect(struct boot_screen *s)
{
	const struct milestone *steps = s->shutdown ? shutdown_steps : milestones;
	unsigned int nr = s->shutdown ? ARRAY_SIZE(shutdown_steps) : ARRAY_SIZE(milestones);
	char msg[512];
	size_t len;
	unsigned int before = s->count;

	for (int n = 0; n < 4096 && kmsg_dump_get_line(&s->iter, false, msg,
						     sizeof(msg) - 1, &len); n++) {
		msg[len] = 0;
		if (s->shutdown && !s->shutdown_started) {
			if (!shutdown_marker(msg))
				continue;
			s->shutdown_started = true;
		}
		for (unsigned int i = 0; i < nr; i++) {
			struct boot_line *line;
			const char *text = steps[i].message;
			u64 stamp = 0, delta = 0;
			bool timed;

			if (!strstr(msg, text))
				continue;
			line = &s->lines[s->count++ % ROWS];
			line->state = steps[i].state;
			strscpy(line->text, text);
			timed = parse_stamp(msg, &stamp);
			if (timed) {
				if (s->have_stamp && stamp >= s->last_stamp_ns)
					delta = stamp - s->last_stamp_ns;
				s->last_stamp_ns = stamp;
				s->have_stamp = true;
			}
			line->stamp_ns = stamp;
			line->delta_ns = delta;
			line->timed = timed;
			break;
		}
	}
	return before != s->count;
}

static void draw_text(u32 *dst, unsigned int stride, const char *text, u32 color,
		      unsigned int scale, unsigned int cols)
{
	const u8 *font = font_vga_8x16.data;
	unsigned int cell_h = 16 * scale;

	for (unsigned int i = 0; i < cols && text[i]; i++, dst += 8 * scale) {
		const u8 *glyph = font + (u8)text[i] * 16;

		for (unsigned int y = 0; y < cell_h; y++)
			for (unsigned int x = 0; x < 8 * scale; x++)
				if (glyph[y / scale] & (0x80 >> (x / scale)))
					dst[y * stride + x] = color;
	}
}

static void format_timing(char *buf, size_t size, const struct boot_line *line)
{
	if (!line->timed) {
		scnprintf(buf, size, "%17s", "-");
		return;
	}
	scnprintf(buf, size, "%4lu.%03lu +%3lu.%03lu",
		  (unsigned long)(line->stamp_ns / NSEC_PER_SEC),
		  (unsigned long)(line->stamp_ns % NSEC_PER_SEC / NSEC_PER_MSEC),
		  (unsigned long)(line->delta_ns / NSEC_PER_SEC),
		  (unsigned long)(line->delta_ns % NSEC_PER_SEC / NSEC_PER_MSEC));
}

static void render(struct boot_screen *s, u32 *pixels, unsigned int stride)
{
	static const u32 colors[] = { 0x59baff, 0x48dfa2, 0xffbb47, 0xff626b };
	unsigned int first = s->count > ROWS ? s->count - ROWS : 0;
	unsigned int dropped = s->count > ROWS ? s->count - ROWS : 0;
	unsigned long now_ms = (unsigned long)(ktime_get_boottime_ns() / NSEC_PER_MSEC);
	char status[COLS + 1];

	memset(pixels, 0, stride * HEIGHT * sizeof(*pixels));
	draw_text(pixels + 140 * stride + 72, stride, "Linux " UTS_RELEASE, 0xffffff,
		  SCALE, COLS);
	draw_text(pixels + 214 * stride + 72, stride,
		  s->shutdown ? "VERMEER   /   SHUTDOWN LOG" : "VERMEER   /   KERNEL BOOT LOG",
		  colors[INFO], SCALE, COLS);
	scnprintf(status, sizeof(status), "UPTIME %4lu.%03lus  LOG %u  DROP %u",
		  now_ms / 1000, now_ms % 1000, s->count, dropped);
	draw_text(pixels + STATUS_Y * stride + 72, stride, status, 0x8ea4b8, SCALE, COLS);
	for (unsigned int i = first; i < s->count; i++) {
		const struct boot_line *line = &s->lines[i % ROWS];
		u32 *row = pixels + (ROW_Y + (i - first) * ROW_H) * stride;
		char timing[TIMING_COLS + 1];

		for (int y = 9; y < 39; y++)
			memset32(row + y * stride + 72, colors[line->state], 30);
		format_timing(timing, sizeof(timing), line);
		draw_text(row + 8 * stride + 108, stride, timing, 0x8ea4b8,
			  TIMING_SCALE, TIMING_COLS);
		draw_text(row + 392, stride, line->text, 0xe3eaf0, SCALE, TEXT_COLS);
	}
	for (int i = 0; i < ARRAY_SIZE(colors); i++) {
		static const char * const labels[] = { "INFO", "READY", "WARNING", "ERROR" };

		draw_text(pixels + 3040 * stride + 72 + 336 * i, stride, labels[i], colors[i],
			  SCALE, COLS);
	}
}

/* N11 is the only internal panel. Wait in its worker, never in atomic enable. */
static DECLARE_COMPLETION(first_frame);

void vermeer_wait_first_frame(void)
{
	wait_for_completion_timeout(&first_frame, msecs_to_jiffies(80));
}
EXPORT_SYMBOL_GPL(vermeer_wait_first_frame);

static int present(struct boot_screen *s)
{
	struct drm_client_buffer *buf = s->back;
	struct iosys_map map;
	int ret;

	if (!buf) {
		buf = drm_client_framebuffer_create(&s->client, WIDTH, HEIGHT, DRM_FORMAT_XRGB8888);
		if (IS_ERR(buf))
			return PTR_ERR(buf);
		s->back = buf;
	}
	if (buf->pitch < WIDTH * 4 || buf->pitch % 4 || buf->pitch > buf->gem->size / HEIGHT)
		return -EINVAL;
	ret = drm_client_buffer_vmap_local(buf, &map);
	if (ret)
		return ret;
	if (!map.is_iomem) {
		render(s, map.vaddr, buf->pitch / 4);
		/* Finish write-combined stores before handing the complete frame to DPU. */
		wmb();
	}
	drm_client_buffer_vunmap_local(buf);
	if (map.is_iomem)
		return -EINVAL;
	scoped_guard(mutex, &s->client.modeset_mutex)
		s->set->fb = buf->fb;
	/* Synchronous commit checks DRM master under lock, including the first flip. */
	ret = drm_client_modeset_commit(&s->client);
	if (!ret)
		swap(s->front, s->back);
	return ret;
}

static void update_screen(struct work_struct *work)
{
	struct boot_screen *s = container_of(to_delayed_work(work), struct boot_screen, update);
	struct drm_device *dev = s->client.dev;

	if (time_before(jiffies, s->deadline) && !READ_ONCE(dev->master) &&
	    system_state <= SYSTEM_RUNNING) {
		u64 now = ktime_get_boottime_ns();

		if (now / NSEC_PER_SEC != s->clock_s) {
			s->clock_s = now / NSEC_PER_SEC;
			s->dirty = true;
		}
		if (collect(s))
			s->dirty = true;
		/* Keep polling after a successful flip; retry a failed present. */
		if (s->dirty && !present(s))
			s->dirty = false;
		queue_delayed_work(system_highpri_wq, &s->update, msecs_to_jiffies(40));
		return;
	}
	scoped_guard(mutex, &s->client.modeset_mutex)
		s->set->fb = s->front->fb;
	drm_client_framebuffer_delete(s->back);
	s->back = NULL;
}

static int stop_screen(struct drm_client_dev *client, bool locked)
{
	struct boot_screen *s = container_of(client, struct boot_screen, client);

	cancel_delayed_work_sync(&s->update);
	drm_client_framebuffer_delete(s->back);
	s->back = NULL;
	return 0;
}

/* Last close also happens on compositor crashes. Require init shutdown logs. */
static int restore_screen(struct drm_client_dev *client)
{
	struct boot_screen *s = container_of(client, struct boot_screen, client);
	struct kmsg_dump_iter tail;
	char msg[256];
	size_t len;

	if (client->suspended || s->shutdown || READ_ONCE(client->dev->master) ||
	    system_state != SYSTEM_RUNNING)
		return -EBUSY;
	kmsg_dump_rewind(&tail);
	if (tail.next_seq > 1024)
		tail.cur_seq = max(tail.cur_seq, tail.next_seq - 1024);
	while (tail.cur_seq < tail.next_seq &&
	       kmsg_dump_get_line(&tail, false, msg, sizeof(msg) - 1, &len)) {
		msg[len] = 0;
		if (!shutdown_marker(msg))
			continue;
		cancel_delayed_work_sync(&s->update);
		s->shutdown = true;
		s->count = 0;
		s->have_stamp = false;
		s->last_stamp_ns = 0;
		s->iter = tail;
		s->iter.cur_seq--;
		s->deadline = jiffies + 15 * HZ;
		queue_delayed_work(system_highpri_wq, &s->update, 0);
		return 0;
	}
	return -ENOENT;
}

/* Called before device_shutdown(). Never take the display from Android. */
static int shutdown_screen(struct notifier_block *nb, unsigned long action, void *data)
{
	struct boot_screen *s = container_of(nb, struct boot_screen, reboot);
	struct drm_device *dev = s->client.dev;
	struct boot_line *line;

	/* Unregister and suspend already hold this lock. Skip a busy display. */
	if (!mutex_trylock(&dev->clientlist_mutex))
		return NOTIFY_DONE;
	cancel_delayed_work_sync(&s->update);
	if (s->client.suspended || READ_ONCE(dev->master))
		goto out;
	if (!s->shutdown) {
		s->shutdown = true;
		s->count = 0;
		s->have_stamp = false;
		s->last_stamp_ns = 0;
		kmsg_dump_rewind(&s->iter);
		if (s->iter.next_seq > 2048)
			s->iter.cur_seq = max(s->iter.cur_seq, s->iter.next_seq - 2048);
	}
	collect(s);
	line = &s->lines[s->count++ % ROWS];
	line->state = INFO;
	if (action == SYS_RESTART)
		strscpy(line->text, "Linux: restarting system");
	else if (action == SYS_HALT)
		strscpy(line->text, "Linux: halting system");
	else
		strscpy(line->text, "Linux: powering off");
	present(s);
out:
	mutex_unlock(&dev->clientlist_mutex);
	return NOTIFY_DONE;
}

static void release_screen(struct drm_client_dev *client)
{
	struct boot_screen *s = container_of(client, struct boot_screen, client);

	if (s->reboot.notifier_call)
		unregister_reboot_notifier(&s->reboot);
	stop_screen(client, false);
	drm_client_framebuffer_delete(s->front);
	drm_client_release(client);
	kfree(s);
}

static const struct drm_client_funcs boot_funcs = {
	.unregister = release_screen,
	.restore = restore_screen,
	.suspend = stop_screen,
};

bool vermeer_boot_screen(struct drm_device *dev)
{
	struct boot_screen *s;
	struct drm_mode_set *set;

	if (!of_machine_is_compatible("xiaomi,vermeer") ||
	    !of_device_is_compatible(dev->dev->of_node, "qcom,sm8550-dpu"))
		return false;
	s = kzalloc(sizeof(*s), GFP_KERNEL);
	if (!s)
		return false;
	INIT_DELAYED_WORK(&s->update, update_screen);
	if (drm_client_init(dev, &s->client, "vermeer-boot", &boot_funcs)) {
		kfree(s);
		return false;
	}
	if (drm_client_modeset_probe(&s->client, 0, 0))
		goto fallback;
	scoped_guard(mutex, &s->client.modeset_mutex) {
		drm_client_for_each_modeset(set, &s->client) {
			if (!set->mode)
				continue;
			if (s->set || set->num_connectors != 1 ||
			    set->connectors[0]->connector_type != DRM_MODE_CONNECTOR_DSI ||
			    set->mode->hdisplay != WIDTH || set->mode->vdisplay != HEIGHT)
				goto fallback;
			s->set = set;
		}
	}
	kmsg_dump_rewind(&s->iter);
	if (s->iter.next_seq > 4096)
		s->iter.cur_seq = max(s->iter.cur_seq, s->iter.next_seq - 4096);
	collect(s);
	if (!s->set || present(s))
		goto fallback;
	complete_all(&first_frame);
	s->reboot.notifier_call = shutdown_screen;
	if (register_reboot_notifier(&s->reboot))
		s->reboot.notifier_call = NULL;
	s->deadline = jiffies + 30 * HZ;
	queue_delayed_work(system_highpri_wq, &s->update, 0);
	drm_client_register(&s->client);
	return true;

fallback:
	release_screen(&s->client);
	return false;
}
