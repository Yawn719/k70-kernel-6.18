// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/uio.h>
#include <sound/soc.h>
#include <sound/vermeer.h>
#include <dt-bindings/sound/qcom,q6dsp-lpass-ports.h>

static bool speaker_only(struct snd_soc_pcm_runtime *fe)
{
	struct snd_soc_dpcm *link;
	bool speaker = false;

	snd_soc_dpcm_mutex_lock(fe);
	for_each_dpcm_be(fe, SNDRV_PCM_STREAM_PLAYBACK, link) {
		if (link->state == SND_SOC_DPCM_LINK_STATE_FREE ||
		    snd_soc_rtd_to_cpu(link->be, 0)->id != SECONDARY_MI2S_RX) {
			speaker = false;
			break;
		}
		speaker = true;
	}
	snd_soc_dpcm_mutex_unlock(fe);
	return speaker;
}

/*
 * 48 kHz biquads, Q28 coefficients (b0, b1, b2, -a1, -a2).
 * High pass 130 Hz Q .707, top 195 Hz Q 1.23 +2.5 dB,
 * 410 Hz Q 1.05 -1 dB, 1200 Hz Q 1 +1.15 dB,
 * 3550 Hz Q 1.45 -3.3 dB, 7800 Hz Q .8 +1.2 dB.
 * Keep 8 fractional bits between sections.
 */
static const int eq[][5] = {
	{ 265224302, -530448604, 265224302, 530410201, -262051552 },
	{ 269232661, -531917047, 262857717, 531917047, -263654922 },
	{ 267666387, -521974360, 255060610, 521974360, -254291542 },
	{ 271027602, -494090286, 229221581, 494090286, -231813728 },
	{ 255076510, -404377117, 197267744, 404377117, -183908798 },
	{ 281644763, -187342827, 76907086, 187342827, -90116394 },
};

/* Bottom: 180 Hz Q 1.22 +4.1 dB. */
static const int bottom_bass[5] = {
	269660963, -532659975, 263146903, 532659975, -264372410
};

static int equalize(s64 delay[][2], int sample, const int *bass)
{
	int x = sample * 256;
	int i;

	for (i = 0; i < ARRAY_SIZE(eq); i++) {
		const int *c = i == 1 ? bass : eq[i];
		s64 acc = (s64)c[0] * x + delay[i][0];
		int y = (acc + (1LL << 27)) >> 28;

		delay[i][0] = (s64)c[1] * x + (s64)c[3] * y + delay[i][1];
		delay[i][1] = (s64)c[2] * x + (s64)c[4] * y;
		x = y;
	}
	return x;
}

/*
 * Delay both channels by 32 frames (0.67 ms). Average Q16 attenuation
 * over that window so a transient does not abruptly change the gain.
 * Hold each new maximum for the full window: every term in the average
 * must protect the delayed peak. Round attenuation up, never gain.
 */
static void limit_pair(struct vermeer_eq_state *s, int left, int right, s16 *pcm)
{
	const int window = ARRAY_SIZE(s->history);
	int peak = max(abs(left), abs(right));
	int pos = s->pos;
	int gain = 65536 - (s->sum + window - 1) / window;

	pcm[0] = ((s64)s->pending[pos][0] * gain + 32768) >> 16;
	pcm[1] = ((s64)s->pending[pos][1] * gain + 32768) >> 16;
	s->pending[pos][0] = left;
	s->pending[pos][1] = right;

	if (s->hold)
		s->hold--;
	else
		s->reduction -= (s->reduction + 4095) >> 12;

	/* Leave about 1 dB of headroom for reconstruction peaks. */
	if (peak > 29200) {
		int needed = 65536 - 29200 * 65536 / peak;
		int step;

		s->reduction = max(s->reduction, needed);
		step = (s->reduction + 4095) >> 12;
		/* Restart the hold if release could expose a following peak. */
		if (s->reduction - needed < step * window)
			s->hold = window - 1;
	}
	s->sum += s->reduction - s->history[pos];
	s->history[pos] = s->reduction;
	s->pos = (pos + 1) % window;
}

static void tune_speakers(struct vermeer_eq_state *state, s16 *pcm, size_t frames)
{
	while (frames--) {
		int left = equalize(state->delay[0], pcm[0], eq[1]);
		int right = equalize(state->delay[1], pcm[1], bottom_bass);

		/* Right slot feeds AW88261 at 0x35. Fixed +4.2 dB. */
		left = (left + 128) >> 8;
		right = ((s64)right * 415 + 32768) >> 16;

		limit_pair(state, left, right, pcm);
		pcm += 2;
	}
}

void vermeer_process_pcm(struct vermeer_eq_state *state,
			 struct snd_pcm_substream *stream, s16 *pcm, size_t frames)
{
	struct snd_pcm_runtime *rt = stream->runtime;

	if (rt->access != SNDRV_PCM_ACCESS_RW_INTERLEAVED ||
	    rt->format != SNDRV_PCM_FORMAT_S16_LE || rt->channels != 2 ||
	    rt->rate != 48000 || !speaker_only(snd_soc_substream_to_rtd(stream))) {
		memset(state, 0, sizeof(*state));
		return;
	}

	tune_speakers(state, pcm, frames);
	pr_info_once("Vermeer speaker EQ and lookahead limiter active\n");
}
EXPORT_SYMBOL_GPL(vermeer_process_pcm);

MODULE_LICENSE("GPL");
