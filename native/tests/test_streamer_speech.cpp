// Streamer speech helpers (streamer_speech.h): the narrator's clip length and the "1B" clip list.
#include "minitest.h"
#include "streamer_speech.h"

TEST(zero_length_clip_runs_to_the_end_of_the_opened_file) {
  CHECK_EQ(static_cast<int>(speech::ClipLength(450019, 0x1216266D, 0x083A2E30, 0)), static_cast<int>(0x1216266D - 0x083A2E30));
  CHECK_EQ(static_cast<int>(speech::ClipLength(450019, 0x1216266D, 0x083A2E30, 0x38D0)), 0x38D0);  // a given length stays
}

TEST(zero_length_fallback_excludes_movies_and_bad_files) {
  CHECK_EQ(static_cast<int>(speech::ClipLength(0, 0x1000, 0, 0)), 0);            // no LSN: nothing was opened
  CHECK_EQ(static_cast<int>(speech::ClipLength(5, 0x7FFFFFFF, 0, 0)), 0);        // a movie
  CHECK_EQ(static_cast<int>(speech::ClipLength(5, 0x1000, 0x2000, 0)), 0);       // offset past the end
}

TEST(an_empty_speech_clip_does_not_hold_the_channel) {
  CHECK(speech::ClipHasNothing(false, 5, 0));
  CHECK(speech::ClipHasNothing(false, 0, 100));
  CHECK(!speech::ClipHasNothing(false, 5, 100));
  CHECK(!speech::ClipHasNothing(true, 5, 0));  // music keeps its unbounded duration
}

TEST(clip_list_parses_two_clips_as_the_game_sends_them) {
  // logged: 1B stream 2 args 0002 | 0004 0000 29D0 03FD DB30 | 0005 0000 B1D0 0460 E330
  const std::uint16_t c[] = {0x1B, 12, 2, 2, 4, 0x0000, 0x29D0, 0x03FD, 0xDB30, 5, 0x0000, 0xB1D0, 0x0460, 0xE330};
  speech::Clip out[4];
  CHECK_EQ(speech::ParseClips(c, 12, out, 4), 2);
  CHECK_EQ(static_cast<int>(out[0].stream), 4);
  CHECK_EQ(static_cast<int>(out[0].length), 0x29D0);
  CHECK_EQ(static_cast<int>(out[0].offset), 0x03FDDB30);
  CHECK_EQ(static_cast<int>(out[1].stream), 5);
  CHECK_EQ(static_cast<int>(out[1].length), 0xB1D0);
  CHECK_EQ(static_cast<int>(out[1].offset), 0x0460E330);
}

TEST(clip_list_never_reads_past_nargs_or_max) {
  const std::uint16_t c[] = {0x1B, 7, 2, 3, 4, 0, 0x10, 0, 0x20, 5, 0, 0x10, 0, 0x30};  // says 3 clips, carries 1.4
  speech::Clip out[4];
  CHECK_EQ(speech::ParseClips(c, 7, out, 4), 1);
  const std::uint16_t d[] = {0x1B, 12, 2, 2, 4, 0, 1, 0, 2, 5, 0, 3, 0, 4};
  CHECK_EQ(speech::ParseClips(d, 12, out, 1), 1);  // capped by max
}

MINITEST_MAIN()
