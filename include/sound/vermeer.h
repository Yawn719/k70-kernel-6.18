/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __SOUND_VERMEER_H
#define __SOUND_VERMEER_H

#include <linux/types.h>

struct snd_pcm_substream;

struct vermeer_eq_state {
	s64 delay[2][6][2];
	int pending[32][2];
	int history[32];
	int sum;
	int pos;
	int hold;
	int reduction;
};

void vermeer_process_pcm(struct vermeer_eq_state *state,
			 struct snd_pcm_substream *stream, s16 *pcm, size_t frames);

#endif
