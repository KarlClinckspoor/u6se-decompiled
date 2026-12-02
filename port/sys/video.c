/* --video FILE (tests, bug reports): the session as a video with its music, through ffmpeg
 * (SE_FFMPEG, or ffmpeg on PATH). Ultima VI's port/sys/video.c, with sound.
 *
 * Pictures: one frame per tick of the game's clock (18.2 a second, the PIT's rate). Under a replay
 * that clock is virtual (timer.c, osi_video_ticks), so the video plays at the game's own pace
 * however fast the replay runs, and the same recording always gives the same video. The frames
 * are the game's screen (plat_video_frame, without the overlay).
 *
 * Sound: while filming, the timer interrupt that plays the music (int 8: the music player and
 * STRAX.DRV's routine) runs from these frames, not the host's clock (port/lib/pit.c's
 * se_timer_video): each frame runs its 1/18.2 s of timer ticks and renders the emulated OPL chip
 * in step with them (strax.c's strax_video_render), into FILE.audio.pcm. At the end ffmpeg puts it
 * beside the pictures (FILE.video.mp4) in FILE. Nothing the game decides on depends on it: the
 * game's state and the dumps are the same with or without --video. There is no live sound
 * meanwhile (portmain.c opens no audio device with --video). */
#include "video.h"
#include "osi.h"
#include "plat.h"
#include "strax.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int se_timer_video;
uint32_t se_timer_divisor(void);
void se_timer_int8(void);

#define AUDIO_RATE 44100u
#define PIT_HZ 1193182u

static FILE *pipe_, *audio_;
static char out_path[1024], video_tmp[1100], audio_tmp[1100];
static uint32_t last_tick;
static int started;
static uint64_t samples_done, ticks_done_pit;   /* audio samples written; PIT counts they cover */
static uint64_t next_int8_pit;                  /* the PIT count of the next timer interrupt */

#ifdef _WIN32
#define popen _popen
#define pclose _pclose
#define PIPE_MODE "wb"
#else
#define PIPE_MODE "w"
#endif

static const char *ffmpeg(void)
{
	const char *ff = getenv("SE_FFMPEG");
	return ff && *ff ? ff : "ffmpeg";
}

int video_open(const char *path)
{
	char cmd[3000];
	snprintf(out_path, sizeof out_path, "%s", path);
	snprintf(video_tmp, sizeof video_tmp, "%s.video.mp4", path);
	snprintf(audio_tmp, sizeof audio_tmp, "%s.audio.pcm", path);
	/* 1193182 / 65536 frames a second; doubled in size, nearest neighbour, for players */
	snprintf(cmd, sizeof cmd,
#ifdef _WIN32
		/* _popen runs cmd /c, which drops the first and the last quote of a line that starts
		 * with one: the whole line in one more pair */
		"\""
#endif
		"\"%s\" -y -loglevel error -f rawvideo -pix_fmt rgb24 -s 320x200 -r 1193182/65536 -i - "
		"-vf scale=640:400:flags=neighbor -c:v libx264 -pix_fmt yuv420p -crf 18 \"%s\""
#ifdef _WIN32
		"\""
#endif
		, ffmpeg(), video_tmp);
	pipe_ = popen(cmd, PIPE_MODE);
	audio_ = fopen(audio_tmp, "wb");
	if (!pipe_ || !audio_) {
		fprintf(stderr, "se: --video: cannot run ffmpeg (set SE_FFMPEG) or write %s\n", audio_tmp);
		return -1;
	}
	se_timer_video = 1;
	strax_video_begin((int)AUDIO_RATE);
	return 0;
}

/* the sound of one frame (65536 PIT counts): the timer interrupts that fall in it, each at its
 * place among the samples */
static void write_audio(void)
{
	static int16_t buf[4096];
	uint64_t end_pit = ticks_done_pit + 65536u;
	uint64_t end_samples = end_pit * AUDIO_RATE / PIT_HZ;
	while (samples_done < end_samples) {
		uint64_t upto = end_samples, s;
		int n;
		if (next_int8_pit < end_pit) {
			s = next_int8_pit * AUDIO_RATE / PIT_HZ;
			if (s <= samples_done) {
				se_timer_int8();
				next_int8_pit += se_timer_divisor();
				continue;
			}
			if (s < upto)
				upto = s;
		}
		n = (int)(upto - samples_done > 4096 ? 4096 : upto - samples_done);
		strax_video_render(buf, n);
		fwrite(buf, sizeof buf[0], (size_t)n, audio_);
		samples_done += (uint64_t)n;
	}
	while (next_int8_pit < end_pit) {             /* those at the frame's very end */
		se_timer_int8();
		next_int8_pit += se_timer_divisor();
	}
	ticks_done_pit = end_pit;
}

static void write_frame(void)
{
	static uint8_t px[320 * 200], pal[768], rgb[320 * 200 * 3];
	int i;
	if (plat_video_frame(px, pal) != 0)	/* the game's screen, without the port's overlay */
		memset(px, 0, sizeof px), memset(pal, 0, sizeof pal);
	for (i = 0; i < 320 * 200; i++) {
		const uint8_t *c = pal + px[i] * 3;
		rgb[i * 3] = (uint8_t)(c[0] << 2 | c[0] >> 4);
		rgb[i * 3 + 1] = (uint8_t)(c[1] << 2 | c[1] >> 4);
		rgb[i * 3 + 2] = (uint8_t)(c[2] << 2 | c[2] >> 4);
	}
	fwrite(rgb, 1, sizeof rgb, pipe_);
	write_audio();
}

static void frames_to(uint32_t now)
{
	uint32_t n;
	if (!started) {
		started = 1;
		last_tick = now;
		write_frame();
		return;
	}
	/* a frame for each tick since the last one (the screen as it is now: between pumps the
	 * game drew nothing the player could see either); a jump of over a minute (a clock set
	 * forward) gives one */
	n = now - last_tick;
	if (n > 18 * 60)
		n = 1;
	while (n--)
		write_frame();
	last_tick = now;
}

int video_recording(void)
{
	return pipe_ != NULL;
}

/* live play (--record, --keys): at the pumps, which come at host-timed moments */
void video_pump(void)
{
	if (pipe_ && !osi_replaying())
		frames_to(osi_ticks());
}

/* a replay: its clock (osi_video_ticks: the virtual ticks of OSI_delay's waits and the time the
 * busy loops would have taken, timer.c) advances at the same points of the game's code in every
 * run, so the same recording gives the same frames */
void video_tick(void)
{
	if (pipe_)
		frames_to(osi_video_ticks());
}

void video_close(void)
{
	char cmd[4000];
	if (!pipe_)
		return;
	pclose(pipe_);
	fclose(audio_);
	pipe_ = 0;
	audio_ = 0;
	se_timer_video = 0;
	snprintf(cmd, sizeof cmd,
#ifdef _WIN32
		"\""
#endif
		"\"%s\" -y -loglevel error -i \"%s\" -f s16le -ar %u -ac 1 -i \"%s\" -c:v copy -c:a aac "
		"-b:a 128k -shortest \"%s\""
#ifdef _WIN32
		"\""
#endif
		, ffmpeg(), video_tmp, AUDIO_RATE, audio_tmp, out_path);
	if (system(cmd) == 0) {
		remove(video_tmp);
		remove(audio_tmp);
	} else {
		fprintf(stderr, "se: --video: ffmpeg could not join %s and %s\n", video_tmp, audio_tmp);
	}
}
