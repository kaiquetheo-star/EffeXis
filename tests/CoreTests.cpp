// Tests of the core model (time, JSON, project edits). No framework: each
// check prints the failing expression and the test returns a non zero code.
//
// Run: ctest, or bin/QuickEditCoreTests.exe

#include <audio/Loudness.h>
#include <audio/Mixer.h>
#include <media/MediaFile.h>

#include <core/EffectPresets.h>
#include <core/History.h>
#include <core/Layers.h>
#include <core/Color.h>
#include <core/Lut.h>
#include <core/Ocio.h>
#include <core/TextEdit.h>
#include <core/Json.h>
#include <core/Project.h>
#include <core/Subtitles.h>
#include <core/Time.h>
#include <core/VideoEffects.h>
#include <media/StillImage.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>


using namespace core;


namespace {

int failures = 0;

#define CHECK(expr) \
    do { \
        if (!(expr)) { \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #expr); \
            failures++; \
        } \
    } while (0)


void testTime()
{
    const Rational fps30 = { 30, 1 };
    const Rational ntsc = { 30000, 1001 };

    CHECK(frameToTime(30, fps30) == TicksPerSecond);
    CHECK(timeToFrame(TicksPerSecond, fps30) == 30);
    CHECK(timeToFrame(TicksPerSecond - 1, fps30) == 29);
    CHECK(timeToFrame(-1, fps30) == -1);

    // NTSC frames round-trip, also far in a long timeline.
    for (int64_t frame : { 0ll, 1ll, 29ll, 30ll, 1798ll, 107892ll, 10000000ll }) {
        CHECK(timeToFrame(frameToTime(frame, ntsc), ntsc) == frame);
    }

    CHECK(formatTimecode(frameToTime(30 * 3661 + 12, fps30), fps30) == "01:01:01:12");
    CHECK(formatTimecode(0, ntsc) == "00:00:00:00");
}


void testJson()
{
    Json json = Json::object();
    json["int"] = (int64_t)9007199254740993ll;   // Not representable as a double
    json["float"] = 0.1;
    json["text"] = "quote \" backslash \\ newline \n \xc3\xa9";
    json["array"].push_back(1);
    json["array"].push_back(true);
    json["array"].push_back(Json());

    const Json parsed = Json::parse(json.dump());

    CHECK(parsed["int"].toInt() == 9007199254740993ll);
    CHECK(parsed["float"].toDouble() == 0.1);
    CHECK(parsed["text"].toString() == json["text"].toString());
    CHECK(parsed["array"].size() == 3);
    CHECK(parsed["array"][1].toBool());
    CHECK(parsed["array"][2].isNull());
    CHECK(parsed["missing"].toInt(42) == 42);

    CHECK(Json::parse("{\"a\": \"\\u00e9\\ud83d\\ude00\"}")["a"].toString() == "\xc3\xa9\xf0\x9f\x98\x80");

    bool threw = false;
    try { Json::parse("{\"a\": }"); } catch (const std::exception&) { threw = true; }
    CHECK(threw);

    // Copies share their content until one of them is modified.
    Json copy = parsed;
    copy["int"] = 1;
    CHECK(parsed["int"].toInt() == 9007199254740993ll);
}


void testProjectEdits()
{
    Project project;
    Sequence& sequence = project.sequence();

    const Id video = project.importMedia("C:/media/clip.mp4");
    const Id music = project.importMedia("C:/media/music.wav");

    CHECK(project.importMedia("C:/media/clip.mp4") == video);
    CHECK(project.findMedia(music)->type == MediaType::Audio);

    const Id v1 = sequence.videoTracks[0].id;
    const Id a2 = sequence.audioTracks[1].id;

    // A video brings its sound, linked, on the sound track of its video track.
    const Id clip = project.addClip(video, v1, 0);
    CHECK(clip != InvalidId);
    CHECK(sequence.videoTracks[0].clips.size() == 1);
    CHECK(sequence.soundTracks[0].clips.size() == 1);
    CHECK(sequence.audioTracks[0].clips.empty());
    CHECK(sequence.videoTracks[0].clips[0].linkGroup != InvalidId);
    CHECK(sequence.videoTracks[0].clips[0].linkGroup == sequence.soundTracks[0].clips[0].linkGroup);

    // A second video on V2 at the same time: its sound on S2.
    CHECK(project.addClip(video, sequence.videoTracks[1].id, 0) != InvalidId);
    CHECK(sequence.soundTracks[1].clips.size() == 1);
    project.removeClips({ sequence.videoTracks[1].clips[0].id });
    CHECK(sequence.soundTracks[1].clips.empty());

    // No overlap: a clip cannot start inside another one.
    CHECK(project.addClip(video, v1, TicksPerSecond) == InvalidId);

    // A clip is shortened to fit before the next one.
    CHECK(project.addClip(music, a2, 20 * TicksPerSecond) != InvalidId);
    CHECK(project.addClip(music, a2, 15 * TicksPerSecond) != InvalidId);
    CHECK(sequence.audioTracks[1].clips[0].duration == 5 * TicksPerSecond);

    // Split at 4 s: both linked clips are cut, the right parts stay linked.
    project.splitAt(4 * TicksPerSecond, { clip });
    CHECK(sequence.videoTracks[0].clips.size() == 2);
    CHECK(sequence.soundTracks[0].clips.size() == 2);
    CHECK(sequence.audioTracks[1].clips.size() == 2);   // Not selected: untouched

    const Clip& right = sequence.videoTracks[0].clips[1];
    CHECK(right.start == 4 * TicksPerSecond);
    CHECK(right.sourceIn == 4 * TicksPerSecond);
    CHECK(right.linkGroup != sequence.videoTracks[0].clips[0].linkGroup);
    CHECK(right.linkGroup == sequence.soundTracks[0].clips[1].linkGroup);

    // Removing a clip removes its link, unless asked for the clip alone.
    project.removeClips({ sequence.soundTracks[0].clips[1].id }, false);
    CHECK(sequence.videoTracks[0].clips.size() == 2);
    CHECK(sequence.soundTracks[0].clips.size() == 1);

    project.removeClips({ right.id });
    CHECK(sequence.videoTracks[0].clips.size() == 1);
    CHECK(sequence.soundTracks[0].clips.size() == 1);
}


void testSaveLoadAndHistory()
{
    Project project;
    const Id media = project.importMedia(std::filesystem::temp_directory_path() / "QuickEditTests" / "media" / "clip.mov");
    project.addClip(media, project.sequence().videoTracks[1].id, 2 * TicksPerSecond);
    project.sequence().frameRate = { 24000, 1001 };

    History history;
    history.reset(project);
    CHECK(!history.modified());

    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "QuickEditTests";
    std::filesystem::create_directories(dir);
    const std::filesystem::path file = dir / "test.qep";

    project.save(file);

    Project loaded;
    loaded.load(file);

    CHECK(loaded.media().size() == 1);
    CHECK(loaded.media()[0].path == project.media()[0].path);
    CHECK(loaded.sequence().frameRate == Rational({ 24000, 1001 }));
    CHECK(loaded.sequence().videoTracks[1].clips.size() == 1);
    CHECK(loaded.sequence().videoTracks[1].clips[0].start == 2 * TicksPerSecond);
    CHECK(loaded.toJson(dir).dump() == project.toJson(dir).dump());

    // The media path is stored relative to the project.
    CHECK(project.toJson(dir)["media"][0]["path"].toString() == "media/clip.mov");

    // New ids never collide with loaded ones.
    CHECK(loaded.newId() > loaded.sequence().videoTracks[1].clips[0].id);

    // Undo / redo
    project.removeClips({ project.sequence().videoTracks[1].clips[0].id });
    history.commit(project, "Delete clips");
    CHECK(history.modified());
    CHECK(history.undoLabel() == "Delete clips");

    history.undo(project);
    CHECK(project.sequence().videoTracks[1].clips.size() == 1);
    CHECK(!history.modified());

    history.redo(project);
    CHECK(project.sequence().videoTracks[1].clips.empty());

    std::filesystem::remove_all(dir);
}

void testMediaFolders()
{
    Project project;
    const Id a = project.importMedia("C:/media/a.mp4");
    const Id b = project.importMedia("C:/media/b.mp4");

    const std::string clips = project.addMediaFolder("", "Clips");
    const std::string day = project.addMediaFolder(clips, "Day 1");
    CHECK(day == "Clips/Day 1");
    CHECK(project.addMediaFolder("", "Clips") == "Clips 2");

    project.moveMediaToFolder(a, day);
    project.moveMediaToFolder(b, clips);
    CHECK(project.renameMediaFolder(clips, "Footage"));
    CHECK(project.findMedia(a)->folder == "Footage/Day 1");
    CHECK(project.findMedia(b)->folder == "Footage");
    CHECK(!project.renameMediaFolder("Footage", "Clips 2"));     // Taken

    // Saved and loaded.
    Project loaded;
    loaded.fromJson(project.toJson({}), {});
    CHECK(loaded.findMedia(a)->folder == "Footage/Day 1");
    CHECK(loaded.mediaFolders().size() == 3);

    // Effects of a clip, saved and loaded.
    {
        Project fx;
        Sequence& sequence = fx.sequence();
        const Id m = fx.importMedia("C:/media/c.mp4");
        const Id clipId = fx.addClip(m, sequence.videoTracks[0].id, 0);
        Clip* clip = fx.findClip(clipId);
        clip->videoEffects.push_back(makeVideoEffect(fx.newId(), "blur"));
        clip->videoEffects.back().parameters[0] = AnimatedValue(25.f);
        sequence.videoTracks[0].videoEffects.push_back(makeVideoEffect(fx.newId(), "color"));

        Project back;
        back.fromJson(fx.toJson({}), {});
        const Clip* loadedClip = back.findClip(clipId);
        CHECK(loadedClip && loadedClip->videoEffects.size() == 1 && loadedClip->videoEffects[0].type == "blur");
        CHECK(loadedClip && loadedClip->videoEffects[0].parameters[0].value == 25.f);
        CHECK(back.sequence().videoTracks[0].videoEffects.size() == 1);
        CHECK(back.sequence().videoTracks[0].videoEffects[0].parameters.size() == 6);
    }

    // Removed: its media go up.
    project.removeMediaFolder("Footage");
    CHECK(project.findMedia(a)->folder.empty());
    CHECK(project.findMedia(b)->folder.empty());
    CHECK(project.mediaFolders().size() == 1);
}


void testSequences()
{
    Project project;
    const Id main = project.sequence().id;
    const Id intro = project.addSequence("Intro");

    CHECK(project.sequences().size() == 2);
    CHECK(project.switchSequence(intro));
    CHECK(project.sequence().name == "Intro");

    // Something in the intro, then the intro in the main sequence.
    const Id text = project.addTextClip(project.sequence().videoTracks[0].id, 0, 3 * TicksPerSecond, "Hello");
    CHECK(text != InvalidId);
    CHECK(project.switchSequence(main));

    const Id nested = project.addSequenceClip(intro, project.sequence().videoTracks[0].id, TicksPerSecond);
    CHECK(nested != InvalidId);
    CHECK(project.findClip(nested)->duration == 3 * TicksPerSecond);
    CHECK(project.sequenceContains(main, intro));

    // Never inside itself, even through another.
    CHECK(project.switchSequence(intro));
    CHECK(project.addSequenceClip(main, project.sequence().videoTracks[1].id, 0) == InvalidId);
    CHECK(project.switchSequence(main));

    // Nested: kept.
    CHECK(!project.removeSequence(intro));

    // Saved and loaded: both, the current one edited.
    Project loaded;
    loaded.fromJson(project.toJson({}), {});
    CHECK(loaded.sequences().size() == 2);
    CHECK(loaded.sequence().id == main);
    CHECK(loaded.findSequence(intro) && loaded.findSequence(intro)->videoTracks[0].clips.size() == 1);
    CHECK(loaded.findClip(nested) && loaded.findClip(nested)->kind == ClipKind::Sequence);

    // The sound of the intro, with the nested clip: at 1 s in the main one.
    CHECK(project.switchSequence(intro));
    const Id voice = project.importMedia("C:/media/voice.wav");
    project.findMedia(voice)->hasAudio = true;
    project.findMedia(voice)->type = MediaType::Audio;
    project.findMedia(voice)->duration = 2 * TicksPerSecond;
    CHECK(project.addClip(voice, project.sequence().audioTracks[0].id, 0) != InvalidId);
    CHECK(project.switchSequence(main));

    auto buffer = std::make_shared<media::AudioBuffer>();
    buffer->sampleRate = project.sequence().sampleRate;
    buffer->samples.assign(2 * 48000 * 2, 0.5f);

    const auto graph = audio::buildMixGraph(project, [&](Id, int) { return buffer; });
    bool found = false;

    // In a sub-track of the sound track of the video track: through the
    // effects of its own track first.
    for (const audio::MixTrack& track : graph->tracks) {
        for (const audio::MixTrack& sub : track.subTracks) {
            for (const audio::MixClip& clip : sub.clips) {
                found |= clip.start == 48000 && clip.length == 2 * 48000;
            }
        }
    }

    CHECK(found);

    // A media removed while another sequence is shown: its clips in the
    // intro go with it, none is left without its media.
    CHECK(project.clipCountOfMedia(voice) == 1);
    project.removeMedia({ voice });
    CHECK(project.findMedia(voice) == nullptr);
    CHECK(project.clipCountOfMedia(voice) == 0);
    CHECK(project.findSequence(intro)->audioTracks[0].clips.empty());
    CHECK(project.findSequence(intro)->videoTracks[0].clips.size() == 1);
}


void testSubtitles()
{
    const std::string srt =
        "\xef\xbb\xbf" "1\r\n00:00:01,500 --> 00:00:03,000\r\nHello\r\nworld\r\n\r\n"
        "2\r\n00:01:00,000 --> 00:01:02,250\r\nSecond\r\n";

    const std::vector<SubtitleCue> cues = parseSrt(srt);
    CHECK(cues.size() == 2);
    CHECK(cues[0].start == secondsToTime(1.5) && cues[0].end == secondsToTime(3.0));
    CHECK(cues[0].text == "Hello\nworld");
    CHECK(cues[1].end == secondsToTime(62.25));

    // Into a track, saved, written back.
    Project project;
    Sequence& sequence = project.sequence();
    sequence.addTrack(TrackType::Subtitle, project.newId(), InvalidId);

    for (const SubtitleCue& cue : cues) {
        CHECK(project.addTextClip(sequence.subtitleTracks[0].id, cue.start, cue.end - cue.start, cue.text) != InvalidId);
    }

    Project loaded;
    loaded.fromJson(project.toJson({}), {});
    CHECK(loaded.sequence().subtitleTracks.size() == 1);
    CHECK(subtitleCues(loaded.sequence()).size() == 2);

    const std::string written = toSrt(subtitleCues(loaded.sequence()));
    CHECK(written.find("00:00:01,500 --> 00:00:03,000\r\nHello\r\nworld") != std::string::npos);
    CHECK(parseSrt(written).size() == 2);

    // Shown at 2 s, at the bottom.
    const std::vector<Clip> shown = subtitleClipsAt(loaded.sequence(), secondsToTime(2.0));
    CHECK(shown.size() == 1 && shown[0].transform.y.value > 0.f);
}


void testOverwrite()
{
    Project project;
    Sequence& sequence = project.sequence();
    const Id music = project.importMedia("C:/media/music.wav");
    project.findMedia(music)->duration = 60 * TicksPerSecond;
    project.findMedia(music)->probed = true;

    const Id a1 = sequence.audioTracks[0].id;
    const Id first = project.addClip(music, a1, 0);
    CHECK(first != InvalidId);
    Track& track = sequence.audioTracks[0];
    track.clips[0].duration = 10 * TicksPerSecond;

    // Over the middle: cut in two, the part after from the right source.
    project.overwrite(a1, 4 * TicksPerSecond, 6 * TicksPerSecond);
    CHECK(track.clips.size() == 2);
    CHECK(track.clips[0].id == first);
    CHECK(track.clips[0].end() == 4 * TicksPerSecond);
    CHECK(track.clips[1].start == 6 * TicksPerSecond);
    CHECK(track.clips[1].sourceIn == 6 * TicksPerSecond);
    CHECK(track.clips[1].end() == 10 * TicksPerSecond);

    // Across an edge of each, and a kept clip untouched.
    const Id second = track.clips[1].id;
    project.overwrite(a1, 3 * TicksPerSecond, 7 * TicksPerSecond, { second });
    CHECK(track.clips[0].end() == 3 * TicksPerSecond);
    CHECK(track.clips[1].start == 6 * TicksPerSecond);

    project.overwrite(a1, 3 * TicksPerSecond, 7 * TicksPerSecond);
    CHECK(track.clips.size() == 2);
    CHECK(track.clips[1].id == second);
    CHECK(track.clips[1].start == 7 * TicksPerSecond);
    CHECK(track.clips[1].sourceIn == 7 * TicksPerSecond);

    // All covered: gone.
    project.overwrite(a1, 0, 20 * TicksPerSecond);
    CHECK(track.clips.empty());

    // A media dropped over a clip: the clip makes room for all of it.
    CHECK(project.addClip(music, a1, 0) != InvalidId);
    CHECK(project.addClip(music, a1, 30 * TicksPerSecond) == InvalidId);
    CHECK(project.addClip(music, a1, 30 * TicksPerSecond, true) != InvalidId);
    CHECK(track.clips.size() == 2);
    CHECK(track.clips[0].end() == 30 * TicksPerSecond);
    CHECK(track.clips[1].duration == 60 * TicksPerSecond);
}


void testAudioStreams()
{
    Clip clip;
    CHECK(clip.audioSource() == -1);

    // Streams 1 and 3 left out: -2 - 0b1010.
    clip.mutedStreams = { 1 };
    clip.removedStreams = { 3 };
    CHECK(clip.audioSource() == -2 - 10);
    CHECK(clip.streamMuted(1) && !clip.streamMuted(3) && clip.streamRemoved(3));

    // A clip of one stream is that stream.
    clip.audioStream = 2;
    CHECK(clip.audioSource() == 2);

    // Saved and loaded with the project.
    Project project;
    const Id media = project.importMedia("C:/media/clip.mp4");
    const Id clipId = project.addClip(media, project.sequence().videoTracks[0].id, 0);
    CHECK(clipId != InvalidId);

    Clip* sound = &project.sequence().soundTracks[0].clips[0];
    sound->mutedStreams = { 0 };
    sound->removedStreams = { 2 };
    project.sequence().soundTracks[0].streamsUnfolded = true;

    Project loaded;
    loaded.fromJson(project.toJson("C:/media"), "C:/media");
    const Clip& again = loaded.sequence().soundTracks[0].clips[0];
    CHECK(again.mutedStreams == std::vector<int>{ 0 });
    CHECK(again.removedStreams == std::vector<int>{ 2 });
    CHECK(loaded.sequence().soundTracks[0].streamsUnfolded);
}


void testRippleDelete()
{
    Project project;
    Sequence& sequence = project.sequence();
    const Id voice = project.importMedia("C:/media/voice.wav");
    const Id music = project.importMedia("C:/media/music.flac");
    project.findMedia(voice)->hasAudio = true;

    const Id a1 = sequence.audioTracks[0].id;
    const Id a2 = sequence.audioTracks[1].id;

    project.addClip(voice, a1, 0);
    project.addClip(music, a2, 0);

    // Cut the voice at 2 s and 3 s, ripple delete the middle part.
    project.splitAt(2 * TicksPerSecond, { sequence.audioTracks[0].clips[0].id });
    project.splitAt(3 * TicksPerSecond, { sequence.audioTracks[0].clips[1].id });
    CHECK(sequence.audioTracks[0].clips.size() == 3);

    project.rippleDelete({ sequence.audioTracks[0].clips[1].id });

    const Track& track = sequence.audioTracks[0];
    CHECK(track.clips.size() == 2);
    CHECK(track.clips[1].start == 2 * TicksPerSecond);
    CHECK(track.clips[1].sourceIn == 3 * TicksPerSecond);
    CHECK(track.clips[1].end() == 9 * TicksPerSecond);

    // The music, on another track, did not move.
    CHECK(sequence.audioTracks[1].clips[0].start == 0);
    CHECK(sequence.audioTracks[1].clips[0].duration == 10 * TicksPerSecond);

    // A gap of 1 s before the voice: closed, the music as before.
    for (Clip& clip : sequence.audioTracks[0].clips) {
        clip.start += TicksPerSecond;
    }

    CHECK(!project.closeGap(a1, 0, 2 * TicksPerSecond));    // Not empty
    CHECK(project.closeGap(a1, 0, TicksPerSecond));
    CHECK(sequence.audioTracks[0].clips[0].start == 0);
    CHECK(sequence.audioTracks[0].clips[1].start == 2 * TicksPerSecond);
    CHECK(sequence.audioTracks[1].clips[0].start == 0);
}


void testAnimation()
{
    AnimatedValue value = 2.f;
    CHECK(value.at(123) == 2.f);

    // Not animated: set changes the constant.
    value.set(10, 3.f);
    CHECK(value.at(0) == 3.f && !value.animated());

    // Keyframes: held before and after, linear in between.
    value.addKey(0, Easing::Linear);
    value.set(TicksPerSecond, 5.f);
    CHECK(value.keys.size() == 2);
    CHECK(value.at(-1) == 3.f);
    CHECK(std::abs(value.at(TicksPerSecond / 2) - 4.f) < 1e-4f);
    CHECK(value.at(2 * TicksPerSecond) == 5.f);

    // Ease in-out is symmetric around the middle.
    value.keys[0].easing = Easing::EaseInOut;
    CHECK(std::abs(value.at(TicksPerSecond / 2) - 4.f) < 1e-4f);
    CHECK(value.at(TicksPerSecond / 4) < 3.5f);

    value.removeKey(0);
    value.removeKey(TicksPerSecond);
    CHECK(!value.animated() && value.at(0) == 5.f);
}


void testTextAndFreeze()
{
    Project project;
    Sequence& sequence = project.sequence();

    // A text, with a styled word, saved and loaded back.
    const Id text = project.addTextClip(sequence.videoTracks[2].id, TicksPerSecond, 3 * TicksPerSecond, "Hello ");
    CHECK(text != InvalidId);

    Clip* textClip = project.findClip(text);
    TextSpan bold = { "wörld", TextStyle() };
    bold.style.color = { 1.f, 0.5f, 0.f, 1.f };
    bold.style.outlineWidth = 4.f;
    textClip->text.spans.push_back(bold);
    textClip->text.animation.in = LetterAnimation::Rise;
    textClip->transform.scale.addKey(0);
    textClip->transform.scale.set(TicksPerSecond, 2.f);

    CHECK(textClip->text.letterCount() == 11);

    const Json json = project.toJson({});
    Project loaded;
    loaded.fromJson(Json::parse(json.dump()), {});

    const Clip* loadedText = loaded.findClip(text);
    CHECK(loadedText && loadedText->kind == ClipKind::Text);
    CHECK(loadedText->text.spans.size() == 2);
    CHECK(loadedText->text.spans[1].text == "wörld");
    CHECK(loadedText->text.spans[1].style == bold.style);
    CHECK(loadedText->text.animation.in == LetterAnimation::Rise);
    CHECK(loadedText->transform.scale.keys.size() == 2);
    CHECK(loadedText->transform.scale.at(TicksPerSecond) == 2.f);

    // Freeze frame at 2 s of a 10 s video with its audio.
    const Id media = project.importMedia("C:/media/tutorial.mp4");
    const Id video = project.addClip(media, sequence.videoTracks[0].id, 0);
    const Id still = project.insertFreezeFrame(video, 2 * TicksPerSecond, 3 * TicksPerSecond);

    CHECK(still != InvalidId);

    const Track& v1 = sequence.videoTracks[0];
    const Track& a1 = sequence.soundTracks[0];

    CHECK(v1.clips.size() == 3);
    CHECK(v1.clips[1].frozen && v1.clips[1].sourceIn == 2 * TicksPerSecond);
    CHECK(v1.clips[2].start == 5 * TicksPerSecond && v1.clips[2].sourceIn == 2 * TicksPerSecond);
    CHECK(v1.clips[2].end() == 13 * TicksPerSecond);

    // The audio leaves a silence during the still.
    CHECK(a1.clips.size() == 2);
    CHECK(a1.clips[0].end() == 2 * TicksPerSecond);
    CHECK(a1.clips[1].start == 5 * TicksPerSecond);

    // The text on V3 did not move.
    CHECK(project.findClip(text)->start == TicksPerSecond);
}


void testCopyPaste()
{
    Project project;
    Sequence& sequence = project.sequence();

    // A video (with its sound) and a styled text after it.
    const Id video = project.importMedia("C:/media/clip.mp4");
    const Id clip = project.addClip(video, sequence.videoTracks[0].id, 2 * TicksPerSecond);
    const Id text = project.addTextClip(sequence.videoTracks[1].id, 5 * TicksPerSecond, TicksPerSecond, "Title");
    project.findClip(text)->text.spans[0].style.color = { 1.f, 0.f, 0.f, 1.f };

    std::vector<Id> selection;
    selection.push_back(clip);
    selection.push_back(text);

    for (const Clip& sound : sequence.soundTracks[0].clips) selection.push_back(sound.id);

    const Json copy = Json::parse(project.copyClips(selection).dump());

    // Into another project, at 10 s: the same tracks, the same spacing,
    // linked again between themselves only, the media imported there.
    Project other;
    const std::vector<Id> pasted = other.pasteClips(copy, 10 * TicksPerSecond);
    Sequence& otherSequence = other.sequence();

    CHECK(pasted.size() == 3);
    CHECK(other.media().size() == 1);
    CHECK(otherSequence.videoTracks[0].clips.size() == 1 && otherSequence.videoTracks[0].clips[0].start == 10 * TicksPerSecond);
    CHECK(otherSequence.soundTracks[0].clips.size() == 1);
    CHECK(otherSequence.videoTracks[0].clips[0].linkGroup == otherSequence.soundTracks[0].clips[0].linkGroup);
    CHECK(otherSequence.videoTracks[0].clips[0].linkGroup != InvalidId);
    CHECK(otherSequence.videoTracks[1].clips.size() == 1 && otherSequence.videoTracks[1].clips[0].start == 13 * TicksPerSecond);
    CHECK(otherSequence.videoTracks[1].clips[0].text.spans[0].style.color.g == 0.f);

    // Twice in the same project: other ids, another link group.
    const std::vector<Id> again = project.pasteClips(copy, 20 * TicksPerSecond);
    CHECK(again.size() == 3);
    CHECK(sequence.videoTracks[0].clips.size() == 2);
    CHECK(sequence.videoTracks[0].clips[1].id != clip);
    CHECK(sequence.videoTracks[0].clips[1].linkGroup != sequence.videoTracks[0].clips[0].linkGroup);
}


void testShaderKinds()
{
    ShaderDef blend;
    CHECK(parseShader("vec3 blend(vec3 base, vec3 layer) { return base * layer; }", blend));
    CHECK(blend.kind == ShaderKind::Blend);

    ShaderDef resample;
    CHECK(parseShader("vec4 resample(vec2 uv) { return source(ivec2(uv * iSourceSize)); }", resample));
    CHECK(resample.kind == ShaderKind::Resample);

    // Saved with the clips and the tracks.
    Project project;
    const Id text = project.addTextClip(project.sequence().videoTracks[0].id, 0, TicksPerSecond, "A");
    project.findClip(text)->blendShader = "builtin:overlay";
    project.findClip(text)->filterShader = "builtin:sharpbilinear";
    project.sequence().videoTracks[1].blendShader = "builtin:difference";

    Project loaded;
    loaded.fromJson(Json::parse(project.toJson({}).dump()), {});
    CHECK(loaded.findClip(text)->blendShader == "builtin:overlay");
    CHECK(loaded.findClip(text)->filterShader == "builtin:sharpbilinear");
    CHECK(loaded.sequence().videoTracks[1].blendShader == "builtin:difference");
    CHECK(loaded.findShader("builtin:overlay") && loaded.findShader("builtin:overlay")->kind == ShaderKind::Blend);
}


void testSequenceResize()
{
    Project project;
    Sequence& sequence = project.sequence();
    sequence.width = 1920;
    sequence.height = 1080;

    // A text off center, growing: the same place and size in a 4K frame.
    const Id text = project.addTextClip(sequence.videoTracks[0].id, 0, TicksPerSecond, "Title");
    Clip* clip = project.findClip(text);
    clip->transform.x = 200.f;
    clip->transform.y = -100.f;
    clip->transform.scale.addKey(0);
    clip->transform.scale.set(TicksPerSecond, 2.f);

    sequence.resize(3840, 2160);
    clip = project.findClip(text);
    CHECK(sequence.width == 3840 && sequence.height == 2160);
    CHECK(clip->transform.x.value == 400.f && clip->transform.y.value == -200.f);
    CHECK(clip->transform.scale.at(0) == 2.f && clip->transform.scale.at(TicksPerSecond) == 4.f);
    CHECK(sequence.subtitleStyle.size == 108.f);
}


void testTransitions()
{
    Project project;
    Sequence& sequence = project.sequence();

    // Two adjacent images on V1, a dissolve of 1 s into the second at 5 s.
    const Id image = project.importMedia("C:/media/still.png");
    const Id a = project.addClip(image, sequence.videoTracks[0].id, 0);
    const Id b = project.addClip(image, sequence.videoTracks[0].id, 5 * TicksPerSecond);
    CHECK(a != InvalidId && b != InvalidId);

    Clip* incoming = project.findClip(b);
    incoming->transitionIn = { TransitionType::Dissolve, TicksPerSecond };

    // Outside the transition: one layer.
    std::vector<LayerRequest> layers = layersAt(sequence, 2 * TicksPerSecond);
    CHECK(layers.size() == 1 && layers[0].clip->id == a && layers[0].opacity == 1.f);

    // Before the cut: the outgoing clip plays, the incoming one holds its
    // first frame on the second slot, fading in.
    layers = layersAt(sequence, 5 * TicksPerSecond - TicksPerSecond / 4);
    CHECK(layers.size() == 2);
    CHECK(layers[0].clip->id == a && layers[0].slot == 0 && !layers[0].still);
    CHECK(layers[1].clip->id == b && layers[1].slot == 1 && layers[1].still && layers[1].localTime == 0);
    CHECK(layers[1].opacity > 0.f && layers[1].opacity < 0.5f);

    // After the cut: the outgoing clip holds its last frame; each clip keeps
    // its slot (its decoder) across the cut.
    layers = layersAt(sequence, 5 * TicksPerSecond + TicksPerSecond / 4);
    CHECK(layers.size() == 2);
    CHECK(layers[0].clip->id == a && layers[0].slot == 0 && layers[0].still);
    CHECK(layers[0].localTime == project.findClip(a)->duration - 1);
    CHECK(layers[1].clip->id == b && layers[1].slot == 1 && layers[1].opacity > 0.5f);

    // Over: the incoming clip alone, on the same decoder.
    layers = layersAt(sequence, 6 * TicksPerSecond);
    CHECK(layers.size() == 1 && layers[0].clip->id == b && layers[0].opacity == 1.f && layers[0].slot == 1);

    // Coming next, decoded ahead: its first frame, with the key it gets then.
    const uint64_t keyOfB = layers[0].key;
    std::vector<LayerRequest> upcoming = upcomingLayers(sequence, 3 * TicksPerSecond, 2 * TicksPerSecond);
    CHECK(upcoming.size() == 1 && upcoming[0].clip->id == b && upcoming[0].localTime == 0 && upcoming[0].key == keyOfB);
    CHECK(upcomingLayers(sequence, TicksPerSecond, 2 * TicksPerSecond).empty());

    // Push: the pictures slide.
    incoming->transitionIn.type = TransitionType::Push;
    layers = layersAt(sequence, 5 * TicksPerSecond);
    CHECK(layers.size() == 2 && layers[0].offsetX < 0.f && layers[1].offsetX > 0.f);

    // Saved and loaded back.
    Project loaded;
    loaded.fromJson(Json::parse(project.toJson({}).dump()), {});
    CHECK(loaded.findClip(b)->transitionIn.type == TransitionType::Push);
    CHECK(loaded.findClip(b)->transitionIn.duration == TicksPerSecond);
    CHECK(loaded.findClip(a)->transitionIn.type == TransitionType::None);
}


void testTextEditing()
{
    TextContent text;
    text.spans.push_back({ "Hello world", TextStyle() });

    CHECK(textLength(text) == 11);

    // Color "world": the span is cut in two.
    TextStyle before = styleAt(text, 7);
    TextStyle after = before;
    after.color = { 1.f, 0.f, 0.f, 1.f };
    applyStyleChange(text, 6, 11, before, after);

    CHECK(text.spans.size() == 2);
    CHECK(text.spans[0].text == "Hello ");
    CHECK(text.spans[1].text == "world");
    CHECK(text.spans[1].style.color.r == 1.f && text.spans[1].style.color.g == 0.f);

    // Bigger "o w": the size changes, the colors stay.
    before = styleAt(text, 5);
    after = before;
    after.size = 200.f;
    applyStyleChange(text, 4, 7, before, after);

    CHECK(text.spans.size() == 4);
    CHECK(text.spans[1].text == "o " && text.spans[1].style.size == 200.f && text.spans[1].style.color.g == 1.f);
    CHECK(text.spans[2].text == "w" && text.spans[2].style.size == 200.f && text.spans[2].style.color.g == 0.f);

    // Typing takes the style of the character before.
    const size_t end = insertText(text, 11, "!\n\xc3\xa9");
    CHECK(end == 14);
    CHECK(textRange(text, 11, 14) == "!\n\xc3\xa9");
    CHECK(styleAt(text, 14).color.g == 0.f);

    // Erasing merges the spans that become equal.
    eraseText(text, 4, 7);
    CHECK(textRange(text, 0, textLength(text)) == "Hellorld!\n\xc3\xa9");
    CHECK(text.spans.size() == 2);

    // Erasing everything keeps a span, for typing.
    eraseText(text, 0, textLength(text));
    CHECK(text.spans.size() == 1 && text.spans[0].text.empty());
    CHECK(insertText(text, 0, "ok") == 2);

    // Words
    TextContent words;
    words.spans.push_back({ "one two, three", TextStyle() });
    CHECK(wordStart(words, 6) == 4 && wordEnd(words, 6) == 7);
}


// Writes a 16 bits PCM WAV file holding a sine wave.
void writeSineWav(const std::filesystem::path& path, uint32_t sampleRate, uint32_t channels, double seconds, double frequency)
{
    const uint32_t frames = (uint32_t)(seconds * sampleRate);
    const uint32_t dataSize = frames * channels * 2;

    std::ofstream file(path, std::ios::binary);

    auto u32 = [&](uint32_t v) { file.write((const char*)&v, 4); };
    auto u16 = [&](uint16_t v) { file.write((const char*)&v, 2); };

    file.write("RIFF", 4); u32(36 + dataSize); file.write("WAVE", 4);
    file.write("fmt ", 4); u32(16); u16(1); u16((uint16_t)channels); u32(sampleRate);
    u32(sampleRate * channels * 2); u16((uint16_t)(channels * 2)); u16(16);
    file.write("data", 4); u32(dataSize);

    for (uint32_t i = 0; i < frames; i++) {
        const int16_t value = (int16_t)(16000.0 * std::sin(2.0 * 3.14159265358979 * frequency * i / sampleRate));

        for (uint32_t c = 0; c < channels; c++) {
            file.write((const char*)&value, 2);
        }
    }
}


void testDecodeAndMix()
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "QuickEditTests";
    std::filesystem::create_directories(dir);
    const std::filesystem::path wav = dir / "sine.wav";

    // Mono 44.1 kHz, decoded to stereo 48 kHz.
    writeSineWav(wav, 44100, 1, 2.0, 440.0);

    const media::ProbeResult probe = media::probe(wav);
    CHECK(probe.hasAudio);
    CHECK(!probe.hasVideo);
    CHECK(probe.sampleRate == 44100);
    CHECK(probe.channels == 1);
    CHECK(std::llabs(probe.duration - 2 * TicksPerSecond) < TicksPerSecond / 100);

    std::atomic<bool> cancel = false;
    auto buffer = std::make_shared<media::AudioBuffer>(media::decodeAudio(wav, 48000, cancel));

    CHECK(buffer->sampleRate == 48000);
    CHECK(std::llabs(buffer->frameCount() - 96000) < 100);

    float peak = 0.f;
    for (float sample : buffer->samples) peak = std::max(peak, std::abs(sample));
    CHECK(peak > 0.3f && peak < 0.6f);

    const media::Waveform waveform = media::Waveform::build(*buffer);
    CHECK(!waveform.levels.empty());
    CHECK(waveform.levels.back().size() == 1);
    CHECK(waveform.levels.back()[0].max > 0.3f);

    // Mix: one clip at 1 s with -6 dB, silent before.
    audio::MixGraph graph;
    graph.sampleRate = 48000;
    graph.tracks.emplace_back().clips.push_back({ 48000, 48000, 0, 0.5f, 0, 0, buffer });

    std::vector<float> output(2 * 48000 * 3);
    audio::mix(graph, 0, 48000 * 3, output.data());

    float before = 0.f, during = 0.f, after = 0.f;
    for (int i = 0; i < 48000; i++) {
        before = std::max(before, std::abs(output[2 * i]));
        during = std::max(during, std::abs(output[2 * (48000 + i)]));
        after = std::max(after, std::abs(output[2 * (96000 + i)]));
    }

    CHECK(before == 0.f);
    CHECK(during > 0.5f * peak - 0.01f && during < 0.5f * peak + 0.01f);
    CHECK(after == 0.f);

    // The edges fade in: the first frame of the clip is almost silent.
    CHECK(std::abs(output[2 * 48000]) < 0.01f);

    // A fade out of half a second: quieter halfway, silent at the end.
    graph.tracks[0].clips[0].fadeOut = 24000;
    audio::mix(graph, 0, 48000 * 3, output.data());

    float early = 0.f, late = 0.f;
    for (int i = 0; i < 4800; i++) {
        early = std::max(early, std::abs(output[2 * (48000 + 4800 + i)]));
        late = std::max(late, std::abs(output[2 * (96000 - 4800 + i)]));
    }

    CHECK(early > 0.5f * peak - 0.01f);
    CHECK(late < 0.2f * peak);

    // An effect on the clip alone: here, silence.
    struct Mute : audio::AudioEffect
    {
        void process(float* samples, int frames, int64_t) override { std::fill(samples, samples + 2 * frames, 0.f); }
    };

    graph.tracks[0].clips[0].fadeOut = 0;
    graph.tracks[0].clips[0].effects.push_back(std::make_shared<Mute>());
    audio::mix(graph, 0, 48000 * 3, output.data());
    CHECK(*std::max_element(output.begin(), output.end()) == 0.f);

    // A sub-track (the sound of a nested sequence) through its own effects,
    // mixed with the clips of its track.
    audio::MixTrack nested;
    nested.clips.push_back(graph.tracks[0].clips[0]);
    graph.tracks[0].clips[0].effects.clear();
    graph.tracks[0].subTracks.push_back(nested);
    audio::mix(graph, 0, 48000 * 3, output.data());

    float mixed = 0.f;
    for (int i = 0; i < 48000; i++) mixed = std::max(mixed, std::abs(output[2 * (48000 + i)]));
    CHECK(mixed > 0.5f * peak - 0.01f && mixed < 0.5f * peak + 0.01f);

    // Twice as fast: the clip plays the source over half its length.
    graph.tracks[0].subTracks.clear();
    graph.tracks[0].clips[0].speed = 2.0;
    graph.tracks[0].clips[0].length = 24000;
    audio::mix(graph, 0, 48000 * 3, output.data());
    CHECK(std::abs(output[2 * (48000 + 30000)]) == 0.f);

    std::filesystem::remove_all(dir);
}


void testLoudness()
{
    // A 1 kHz sine at -20 dBFS on both channels reads about -20 LUFS (the
    // K-weighting is close to 0 dB there).
    audio::LoudnessMeter meter(48000);
    std::vector<float> samples(2 * 48000 * 5);

    for (size_t i = 0; i < samples.size() / 2; i++) {
        samples[2 * i] = samples[2 * i + 1] = 0.1f * std::sin(2.f * 3.14159265f * 1000.f * (float)i / 48000.f);
    }

    meter.add(samples.data(), (int64_t)samples.size() / 2);
    CHECK(std::abs(meter.integratedLufs() - (-20.0)) < 0.3);
    CHECK(std::abs(meter.peak() - 0.1f) < 0.001f);

    // To -14 LUFS: +6 dB, the peak staying under -1 dBFS.
    CHECK(std::abs(audio::normalizationGainDb(-20.0, 0.1f, -14.0) - 6.0) < 1e-9);
    CHECK(std::abs(audio::normalizationGainDb(-20.0, 0.5f, -14.0) - (-1.0 - 20.0 * std::log10(0.5))) < 1e-6);

    // Silence: below the gate, nothing applied.
    audio::LoudnessMeter silent(48000);
    std::vector<float> zeros(2 * 48000, 0.f);
    silent.add(zeros.data(), 48000);
    CHECK(silent.integratedLufs() < audio::LoudnessMeter::Silence);
    CHECK(audio::normalizationGainDb(silent.integratedLufs(), 0.f, -14.0) == 0.0);
}


void testSpeedAndTracks()
{
    Project project;
    Sequence& sequence = project.sequence();

    const Id video = project.importMedia("C:/media/clip.mp4");
    project.findMedia(video)->duration = 10 * TicksPerSecond;

    const Id v1 = sequence.videoTracks[0].id;
    const Id first = project.addClip(video, v1, 0);
    const Id second = project.addClip(video, v1, 12 * TicksPerSecond);
    CHECK(first != InvalidId && second != InvalidId);

    // Twice as fast: half as long, with its sound; the next clip follows.
    CHECK(project.setClipSpeed(first, 2.0));
    CHECK(sequence.videoTracks[0].clips[0].duration == 5 * TicksPerSecond);
    CHECK(sequence.soundTracks[0].clips[0].duration == 5 * TicksPerSecond);
    CHECK(sequence.soundTracks[0].clips[0].speed == 2.0);
    CHECK(sequence.videoTracks[0].clips[1].start == 7 * TicksPerSecond);
    CHECK(sequence.soundTracks[0].clips[1].start == 7 * TicksPerSecond);
    CHECK(!project.setClipSpeed(first, 2.0));

    // The media at a time of the clip, and a cut keeping it.
    CHECK(sequence.videoTracks[0].clips[0].sourceAt(TicksPerSecond) == 2 * TicksPerSecond);
    project.splitAt(TicksPerSecond, { first });
    CHECK(sequence.videoTracks[0].clips[1].sourceIn == 2 * TicksPerSecond);
    CHECK(sequence.videoTracks[0].clips[1].speed == 2.0);

    // Saved and loaded.
    Project loaded;
    loaded.fromJson(project.toJson({}), {});
    CHECK(loaded.sequence().videoTracks[0].clips[0].speed == 2.0);

    // Size in the frame: a 1280 x 720 window in a 1920 x 1080 sequence.
    CHECK(fitScale(FitMode::Fit, 1920.f, 1080.f, 1280.f, 720.f) == 1.5f);
    CHECK(fitScale(FitMode::Fill, 1920.f, 1080.f, 1000.f, 1000.f) == 1.92f);
    CHECK(fitScale(FitMode::Native, 1920.f, 1080.f, 1280.f, 720.f) == 1.f);

    sequence.videoTracks[0].clips[0].fit = FitMode::Native;
    sequence.videoTracks[0].clips[0].filter = ScaleFilter::Nearest;
    sequence.videoTracks[0].clips[0].blend = BlendMode::Screen;
    sequence.videoTracks[0].blend = BlendMode::Multiply;
    sequence.videoTracks[0].height = 4.5f;
    Project native;
    native.fromJson(project.toJson({}), {});
    CHECK(native.sequence().videoTracks[0].clips[0].fit == FitMode::Native);
    CHECK(native.sequence().videoTracks[0].clips[0].filter == ScaleFilter::Nearest);
    CHECK(native.sequence().videoTracks[0].clips[0].blend == BlendMode::Screen);
    CHECK(native.sequence().videoTracks[0].blend == BlendMode::Multiply);
    CHECK(native.sequence().videoTracks[0].height == 4.5f);

    // A text rolling up on a box, saved and loaded.
    {
        const Id textClip = project.addTextClip(sequence.videoTracks[0].id, 40 * TicksPerSecond, TicksPerSecond, "Credits");
        Clip* clip = project.findClip(textClip);
        CHECK(clip != nullptr);
        clip->text.motion = TextMotion::Roll;
        clip->text.background.enabled = true;
        clip->text.background.fullWidth = true;
        clip->text.background.padding = 12.f;

        Project texts;
        texts.fromJson(project.toJson({}), {});
        const Clip* loaded = texts.findClip(textClip);
        CHECK(loaded && loaded->text.motion == TextMotion::Roll);
        CHECK(loaded && loaded->text.background == clip->text.background);

        project.removeClips({ textClip });
    }

    // A file of two audio streams: one clip each, then mixed again.
    project.findMedia(video)->audioStreams = { "Computer sound", "Microphone" };
    const Id soundClip = sequence.soundTracks[0].clips[0].id;
    const size_t audioClips = sequence.audioTracks[0].clips.size();

    CHECK(project.unfoldAudioStreams(soundClip));
    CHECK(project.findClip(soundClip)->audioStream == 0);
    CHECK(sequence.audioTracks[0].clips.size() == audioClips + 1);
    CHECK(sequence.audioTracks[0].clips.back().audioStream == 1);
    CHECK(sequence.audioTracks[0].clips.back().linkGroup == project.findClip(soundClip)->linkGroup);
    CHECK(!project.unfoldAudioStreams(soundClip));

    Project streams;
    streams.fromJson(project.toJson({}), {});
    CHECK(streams.findMedia(video)->audioStreamName(1) == "Microphone");
    CHECK(streams.findClip(soundClip)->audioStream == 0);

    CHECK(project.foldAudioStreams(soundClip));
    CHECK(project.findClip(soundClip)->audioStream == -1);
    CHECK(sequence.audioTracks[0].clips.size() == audioClips);

    // Tracks: a video track goes with its sound track; one stays.
    const size_t videos = sequence.videoTracks.size();
    CHECK(sequence.removeTrack(sequence.soundTracks[1].id));
    CHECK(sequence.videoTracks.size() == videos - 1);
    CHECK(sequence.soundTracks.size() == videos - 1);
    CHECK(sequence.videoTracks[1].name == "V2");

    while (sequence.videoTracks.size() > 1) {
        CHECK(sequence.removeTrack(sequence.videoTracks.back().id));
    }

    CHECK(!sequence.removeTrack(sequence.videoTracks[0].id));

    const size_t audios = sequence.audioTracks.size();
    CHECK(sequence.removeTrack(sequence.audioTracks[0].id));
    CHECK(sequence.audioTracks.size() == audios - 1);
    CHECK(sequence.audioTracks.empty() || sequence.audioTracks[0].name == "A1");
}


void testLutParsing()
{
    // A 3D LUT of 2 points per edge: black and white.
    const std::string cube =
        "# A comment\n"
        "TITLE \"Test\"\n"
        "LUT_3D_SIZE 2\n"
        "DOMAIN_MIN 0.0 0.0 0.0\n"
        "DOMAIN_MAX 1.0 1.0 1.0\n"
        "0.0 0.0 0.0\n"
        "1.0 0.0 0.0\n"
        "0.0 1.0 0.0\n"
        "1.0 1.0 0.0\n"
        "0.0 0.0 1.0\n"
        "1.0 0.0 1.0\n"
        "0.0 1.0 1.0\n"
        "1.0 1.0 1.0\n";

    std::string error;
    Lut lut;
    CHECK(lut.readCube(cube, error));
    CHECK(error.empty());
    CHECK(lut.valid());
    CHECK(lut.title == "Test");
    CHECK(lut.size3D == 2);
    CHECK(lut.size1D == 0);
    CHECK(!lut.shaper);
    CHECK(lut.entries.size() == 8 * 3);

    // A file with a byte order mark and Windows line endings.
    const std::string bom = "\xEF\xBB\xBF" "TITLE \"Bom\"\r\n# comment\r\nLUT_1D_SIZE 2\r\n0 0 0\r\n1 1 1\r\n";
    Lut marked;
    CHECK(marked.readCube(bom, error));
    CHECK(marked.title == "Bom");
    CHECK(marked.size1D == 2);
    CHECK(marked.valid());

    // The corners, through the interpolation.
    const std::array<float, 3> white = lut.apply({ 1.f, 1.f, 1.f }, LutInterpolation::Tetrahedral);
    CHECK(std::abs(white[0] - 1.f) < 1e-6f && std::abs(white[1] - 1.f) < 1e-6f && std::abs(white[2] - 1.f) < 1e-6f);

    const std::array<float, 3> red = lut.apply({ 1.f, 0.f, 0.f }, LutInterpolation::Trilinear);
    CHECK(std::abs(red[0] - 1.f) < 1e-6f && std::abs(red[1]) < 1e-6f);

    // A domain of 0 to 2: 1.0 is read as the middle.
    const std::string domain =
        "LUT_1D_SIZE 3\n"
        "DOMAIN_MIN 0 0 0\n"
        "DOMAIN_MAX 2 2 2\n"
        "0 0 0\n"
        "0.5 0.5 0.5\n"
        "1 1 1\n";

    CHECK(lut.readCube(domain, error));
    CHECK(lut.size1D == 3);
    CHECK(lut.size3D == 0);

    const std::array<float, 3> middle = lut.apply({ 1.f, 1.f, 1.f }, LutInterpolation::Tetrahedral);
    CHECK(std::abs(middle[0] - 0.5f) < 1e-6f && std::abs(middle[1] - 0.5f) < 1e-6f && std::abs(middle[2] - 0.5f) < 1e-6f);

    // A 1D shaper before a 3D LUT: the 1D first, then its 3D.
    const std::string shaper =
        "LUT_1D_SIZE 2\n"
        "LUT_3D_SIZE 2\n"
        "0 0 0\n"
        "1 1 1\n"
        "0 0 0\n"
        "1 0 0\n"
        "0 1 0\n"
        "1 1 0\n"
        "0 0 1\n"
        "1 0 1\n"
        "0 1 1\n"
        "1 1 1\n";

    CHECK(lut.readCube(shaper, error));
    CHECK(lut.shaper);
    CHECK(lut.size1D == 2);
    CHECK(lut.size3D == 2);
    CHECK(lut.lutOffset() == 6);
    CHECK(lut.shaperOffset() == 0);

    // A truncated file: an error, not a LUT.
    std::string truncated = cube;
    truncated.resize(truncated.rfind("1.0 1.0 1.0\n"));
    CHECK(!lut.readCube(truncated, error));
    CHECK(!error.empty());
    CHECK(!lut.valid());

    // Not a LUT at all.
    CHECK(!lut.readCube("hello world", error));
    CHECK(!error.empty());
    CHECK(!lut.valid());

    // Missing from the disk.
    CHECK(lutFromCubeFile("C:/nowhere/missing.cube", error).valid() == false);
    CHECK(!error.empty());
}


// A trilinear interpolation of a grid written for the tests: the reference
// the CPU implementation is compared with.
std::array<double, 3> referenceTrilinear(const std::vector<float>& entries, int size, const std::array<double, 3>& p)
{
    const int last = size - 1;
    const int i0 = std::clamp((int)std::floor(p[0] * last), 0, last - 1);
    const int i1 = std::clamp((int)std::floor(p[1] * last), 0, last - 1);
    const int i2 = std::clamp((int)std::floor(p[2] * last), 0, last - 1);

    const double fr = std::clamp(p[0] * last - i0, 0.0, 1.0);
    const double fg = std::clamp(p[1] * last - i1, 0.0, 1.0);
    const double fb = std::clamp(p[2] * last - i2, 0.0, 1.0);

    std::array<double, 3> out = {};

    for (int dr = 0; dr < 2; dr++) {
        for (int dg = 0; dg < 2; dg++) {
            for (int db = 0; db < 2; db++) {
                const double weight = (dr ? fr : 1.0 - fr) * (dg ? fg : 1.0 - fg) * (db ? fb : 1.0 - fb);
                const size_t entry = 3 * (((size_t)(i2 + db) * size + (i1 + dg)) * size + (i0 + dr));

                for (int channel = 0; channel < 3; channel++) {
                    out[(size_t)channel] += weight * entries[entry + (size_t)channel];
                }
            }
        }
    }

    return out;
}


// The value of a point of a cube by barycentric coordinates inside each of
// the six tetrahedra: the point belongs to one, and its weights are found by
// solving three equations (a derivation of its own, not the order of the
// fractions).
std::array<double, 3> referenceTetrahedral(const std::vector<float>& entries, int size, const std::array<double, 3>& p)
{
    static const int tetrahedra[6][4][3] = {
        { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 1, 1, 1 } },
        { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 0, 1 }, { 1, 1, 1 } },
        { { 0, 0, 0 }, { 0, 0, 1 }, { 1, 0, 1 }, { 1, 1, 1 } },
        { { 0, 0, 0 }, { 0, 0, 1 }, { 0, 1, 1 }, { 1, 1, 1 } },
        { { 0, 0, 0 }, { 0, 1, 0 }, { 0, 1, 1 }, { 1, 1, 1 } },
        { { 0, 0, 0 }, { 0, 1, 0 }, { 1, 1, 0 }, { 1, 1, 1 } },
    };

    const int last = size - 1;
    const double x = std::clamp(p[0], 0.0, 1.0) * last;
    const double y = std::clamp(p[1], 0.0, 1.0) * last;
    const double z = std::clamp(p[2], 0.0, 1.0) * last;

    const int i0 = std::clamp((int)std::floor(x), 0, last - 1);
    const int i1 = std::clamp((int)std::floor(y), 0, last - 1);
    const int i2 = std::clamp((int)std::floor(z), 0, last - 1);

    const std::array<double, 3> local = { x - i0, y - i1, z - i2 };

    for (const auto& tetrahedron : tetrahedra) {
        // The three edges from the first vertex; the weights solve
        // local = w1 * e1 + w2 * e2 + w3 * e3.
        const std::array<double, 3> e1 = { (double)(tetrahedron[1][0] - tetrahedron[0][0]),
            (double)(tetrahedron[1][1] - tetrahedron[0][1]), (double)(tetrahedron[1][2] - tetrahedron[0][2]) };
        const std::array<double, 3> e2 = { (double)(tetrahedron[2][0] - tetrahedron[0][0]),
            (double)(tetrahedron[2][1] - tetrahedron[0][1]), (double)(tetrahedron[2][2] - tetrahedron[0][2]) };
        const std::array<double, 3> e3 = { (double)(tetrahedron[3][0] - tetrahedron[0][0]),
            (double)(tetrahedron[3][1] - tetrahedron[0][1]), (double)(tetrahedron[3][2] - tetrahedron[0][2]) };

        // Cramer's rule on the 3x3 matrix of the edges.
        const auto det = [](const std::array<double, 3>& a, const std::array<double, 3>& b, const std::array<double, 3>& c) {
            return a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0]);
        };

        const double d = det(e1, e2, e3);

        if (std::abs(d) < 1e-12) {
            continue;
        }

        const double w1 = det(local, e2, e3) / d;
        const double w2 = det(e1, local, e3) / d;
        const double w3 = det(e1, e2, local) / d;
        const double w0 = 1.0 - w1 - w2 - w3;

        if (w0 < -1e-9 || w1 < -1e-9 || w2 < -1e-9 || w3 < -1e-9) {
            continue;
        }

        const double weights[4] = { w0, w1, w2, w3 };
        std::array<double, 3> out = {};

        for (int corner = 0; corner < 4; corner++) {
            const size_t entry = 3 * (((size_t)(i2 + tetrahedron[corner][2]) * size + (i1 + tetrahedron[corner][1])) * size
                + (i0 + tetrahedron[corner][0]));

            for (int channel = 0; channel < 3; channel++) {
                out[(size_t)channel] += weights[corner] * entries[entry + (size_t)channel];
            }
        }

        return out;
    }

    return {};
}


void testLutInterpolation()
{
    // A grid of 3 points per edge, with values that bend the interior.
    const int size = 3;
    std::vector<float> entries((size_t)size * size * size * 3, 0.f);

    for (int b = 0; b < size; b++) {
        for (int g = 0; g < size; g++) {
            for (int r = 0; r < size; r++) {
                const double rr = r / (double)(size - 1);
                const double gg = g / (double)(size - 1);
                const double bb = b / (double)(size - 1);
                const size_t entry = 3 * (((size_t)b * size + g) * size + r);
                entries[entry] = (float)(0.5 * rr + 0.5 * rr * gg);
                entries[entry + 1] = (float)(0.5 * gg + 0.5 * bb);
                entries[entry + 2] = (float)(0.5 * bb + 0.5 * rr);
            }
        }
    }

    Lut lut;
    lut.size3D = size;
    lut.size1D = 0;
    lut.entries = entries;

    // The points of the grid: the two interpolations give the value there.
    for (int b = 0; b < size; b++) {
        for (int g = 0; g < size; g++) {
            for (int r = 0; r < size; r++) {
                const std::array<float, 3> point = { (float)r / (size - 1), (float)g / (size - 1), (float)b / (size - 1) };
                const std::array<float, 3> trilinear = lut.apply(point, LutInterpolation::Trilinear);
                const std::array<float, 3> tetrahedral = lut.apply(point, LutInterpolation::Tetrahedral);
                const size_t entry = 3 * (((size_t)b * size + g) * size + r);

                for (int channel = 0; channel < 3; channel++) {
                    CHECK(std::abs(trilinear[(size_t)channel] - entries[entry + (size_t)channel]) < 1e-6f);
                    CHECK(std::abs(tetrahedral[(size_t)channel] - entries[entry + (size_t)channel]) < 1e-6f);
                }
            }
        }
    }

    // Between the points: the two differ, and both follow the references.
    double largestDifference = 0.0;

    for (int sample = 1; sample <= 500; sample++) {
        const std::array<float, 3> point = { 0.05f + 0.0017f * (float)(sample % 500), 0.06f + 0.0013f * (float)((sample * 7) % 500),
            0.07f + 0.0011f * (float)((sample * 13) % 500) };

        const std::array<float, 3> trilinear = lut.apply(point, LutInterpolation::Trilinear);
        const std::array<float, 3> tetrahedral = lut.apply(point, LutInterpolation::Tetrahedral);

        const std::array<double, 3> pointDouble = { point[0], point[1], point[2] };
        const std::array<double, 3> referenceTri = referenceTrilinear(entries, size, pointDouble);
        const std::array<double, 3> referenceTetra = referenceTetrahedral(entries, size, pointDouble);

        for (int channel = 0; channel < 3; channel++) {
            CHECK(std::abs(trilinear[(size_t)channel] - referenceTri[(size_t)channel]) < 1e-5);
            CHECK(std::abs(tetrahedral[(size_t)channel] - referenceTetra[(size_t)channel]) < 1e-5);
            largestDifference = std::max(largestDifference, (double)std::abs(trilinear[(size_t)channel] - tetrahedral[(size_t)channel]));
        }
    }

    CHECK(largestDifference > 1e-4);

    // Continuous: a step along a line never jumps.
    double largestStep = 0.0;
    std::array<float, 3> before = lut.apply({ 0.1f, 0.2f, 0.3f }, LutInterpolation::Tetrahedral);

    for (int step = 1; step <= 1000; step++) {
        const float t = (float)step / 1000.f;
        const std::array<float, 3> point = { 0.1f + 0.8f * t, 0.2f + 0.3f * t, 0.3f + 0.5f * t };
        const std::array<float, 3> value = lut.apply(point, LutInterpolation::Tetrahedral);

        for (int channel = 0; channel < 3; channel++) {
            largestStep = std::max(largestStep, (double)std::abs(value[(size_t)channel] - before[(size_t)channel]));
        }

        before = value;
    }

    CHECK(largestStep < 0.02);
}


// An identity LUT of a .cube text, one point a line.
std::string identityCube(int size, bool oneD)
{
    std::string text = oneD ? "LUT_1D_SIZE " + std::to_string(size) + "\n" : "LUT_3D_SIZE " + std::to_string(size) + "\n";
    char line[96];

    if (oneD) {
        for (int i = 0; i < size; i++) {
            const double value = i / (double)(size - 1);
            std::snprintf(line, sizeof(line), "%.9f %.9f %.9f\n", value, value, value);
            text += line;
        }

        return text;
    }

    for (int b = 0; b < size; b++) {
        for (int g = 0; g < size; g++) {
            for (int r = 0; r < size; r++) {
                std::snprintf(line, sizeof(line), "%.9f %.9f %.9f\n", r / (double)(size - 1), g / (double)(size - 1), b / (double)(size - 1));
                text += line;
            }
        }
    }

    return text;
}


void testLutIdentity()
{
    constexpr float Limit = 1.f / 1024.f;

    // A 3D identity LUT of 33 points per edge, both interpolations.
    std::string error;
    Lut lut;
    CHECK(lut.readCube(identityCube(33, false), error));
    CHECK(lut.valid());

    for (const LutInterpolation interpolation : { LutInterpolation::Trilinear, LutInterpolation::Tetrahedral }) {
        float largest = 0.f;

        for (int sample = 0; sample < 2000; sample++) {
            const std::array<float, 3> point = { 0.001f + 0.00049f * (float)(sample % 1999), 0.003f + 0.00047f * (float)((sample * 3) % 1999),
                0.007f + 0.00043f * (float)((sample * 11) % 1999) };

            const std::array<float, 3> value = lut.apply(point, interpolation);

            for (int channel = 0; channel < 3; channel++) {
                largest = std::max(largest, std::abs(value[(size_t)channel] - point[(size_t)channel]));
            }
        }

        CHECK(largest < Limit);
    }

    // A 1D identity LUT.
    CHECK(lut.readCube(identityCube(1024, true), error));
    CHECK(lut.valid());

    float largest = 0.f;

    for (int sample = 0; sample < 2000; sample++) {
        const std::array<float, 3> point = { 0.001f + 0.00049f * (float)(sample % 1999), 0.003f + 0.00047f * (float)((sample * 3) % 1999),
            0.007f + 0.00043f * (float)((sample * 11) % 1999) };

        const std::array<float, 3> value = lut.apply(point, LutInterpolation::Tetrahedral);

        for (int channel = 0; channel < 3; channel++) {
            largest = std::max(largest, std::abs(value[(size_t)channel] - point[(size_t)channel]));
        }
    }

    CHECK(largest < Limit);
}


void testColorNodes()
{
    Project project;
    CHECK(project.lutInterpolation() == LutInterpolation::Tetrahedral);

    const Id media = project.importMedia("C:/media/clip.mp4");
    const Id clipId = project.addClip(media, project.sequence().videoTracks[0].id, 0);
    CHECK(clipId != InvalidId);

    Clip* clip = project.findClip(clipId);
    CHECK(clip != nullptr);

    ColorNode node = makeColorNode();
    CHECK(node.enabled);
    CHECK(node.lut.empty());
    CHECK(node.adjustment.size() == 6);
    node.lut = "C:/luts/look.cube";
    node.enabled = false;
    node.adjustment[0].value = 0.25f;
    clip->colorNodes.push_back(node);

    ColorNode second = makeColorNode();
    clip->colorNodes.push_back(second);
    CHECK(clip->colorNodes.size() == 2);

    project.setLutInterpolation(LutInterpolation::Trilinear);

    const Json json = project.toJson({});
    CHECK(json["lutInterpolation"].toString() == "trilinear");

    Project loaded;
    loaded.fromJson(Json::parse(json.dump()), {});

    CHECK(loaded.lutInterpolation() == LutInterpolation::Trilinear);

    const Clip* restored = loaded.findClip(clipId);
    CHECK(restored != nullptr);
    CHECK(restored->colorNodes.size() == 2);

    if (restored && restored->colorNodes.size() == 2) {
        CHECK(!restored->colorNodes[0].enabled);
        CHECK(restored->colorNodes[0].lut == "C:/luts/look.cube");
        CHECK(std::abs(restored->colorNodes[0].adjustment[0].value - 0.25f) < 1e-6f);
        CHECK(restored->colorNodes[1].enabled);
        CHECK(restored->colorNodes[1].lut.empty());
    }

    project.setLutInterpolation(LutInterpolation::Tetrahedral);
    CHECK(project.toJson({})["lutInterpolation"].toString() == "tetrahedral");
}


void testGradesAndStills()
{
    Project project;
    const Id media = project.importMedia(std::filesystem::temp_directory_path() / "QuickEditTests" / "color.mp4");
    const Id clipId = project.addClip(media, project.sequence().videoTracks[0].id, 0);
    CHECK(clipId != InvalidId);

    Clip* clip = project.findClip(clipId);
    CHECK(clip != nullptr);

    // The grade of the source, and one the destination already has.
    std::vector<ColorNode> source(2, makeColorNode());
    source[0].lut = "C:/luts/a.cube";
    source[1].lut = "C:/luts/b.cube";
    source[1].enabled = false;
    source[1].adjustment[0].value = 0.5f;

    std::vector<ColorNode> destination(1, makeColorNode());
    destination[0].lut = "C:/luts/old.cube";

    // Apply: the destination becomes the source.
    applyGrade(destination, source);
    CHECK(destination.size() == 2);
    CHECK(destination[0].lut == "C:/luts/a.cube");
    CHECK(destination[1].lut == "C:/luts/b.cube");
    CHECK(!destination[1].enabled);
    CHECK(std::abs(destination[1].adjustment[0].value - 0.5f) < 1e-6f);

    // Append: the source after what the destination had, in their order.
    std::vector<ColorNode> appended(1, makeColorNode());
    appended[0].lut = "C:/luts/first.cube";
    appendGrade(appended, source);
    CHECK(appended.size() == 3);
    CHECK(appended[0].lut == "C:/luts/first.cube");
    CHECK(appended[1].lut == "C:/luts/a.cube");
    CHECK(appended[2].lut == "C:/luts/b.cube");

    // Undo: each action is a step of the history, which brings the chain of
    // the project back to what it was. The project is rebuilt from its
    // snapshot by an undo, so the clip is looked up each time.
    History history;
    history.reset(project);
    CHECK(!history.modified());

    applyGrade(project.findClip(clipId)->colorNodes, source);
    history.commit(project, "Apply grade");
    CHECK(project.findClip(clipId)->colorNodes.size() == 2);

    history.undo(project);
    CHECK(project.findClip(clipId)->colorNodes.empty());
    CHECK(!history.modified());

    history.redo(project);
    CHECK(project.findClip(clipId)->colorNodes.size() == 2);

    std::vector<ColorNode> extra(1, makeColorNode());
    extra[0].lut = "C:/luts/last.cube";
    appendGrade(project.findClip(clipId)->colorNodes, extra);
    history.commit(project, "Append grade");
    CHECK(project.findClip(clipId)->colorNodes.size() == 3);
    CHECK(project.findClip(clipId)->colorNodes.back().lut == "C:/luts/last.cube");

    history.undo(project);
    CHECK(project.findClip(clipId)->colorNodes.size() == 2);

    // The grade of a still, applied to the clip.
    Still fromStill;
    fromStill.name = "Still 2";
    fromStill.colorNodes = source;
    const Id secondStill = project.addStill(fromStill).id;
    applyGrade(project.findClip(clipId)->colorNodes, project.findStill(secondStill)->colorNodes);
    history.commit(project, "Apply still grade");
    CHECK(project.findClip(clipId)->colorNodes.size() == 2);
    CHECK(project.findClip(clipId)->colorNodes[0].lut == "C:/luts/a.cube");

    // The project as the gallery sees it now, without that still.
    project.removeStill(secondStill);

    // A folder of LUTs, with subfolders, and files that are not LUTs.
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "QuickEditTests" / "luts";
    std::filesystem::create_directories(folder / "nested" / "deeper");

    const auto touch = [](const std::filesystem::path& path) {
        std::ofstream file(path, std::ios::binary);
        file << "LUT_3D_SIZE 2\n";
    };

    touch(folder / "a.cube");
    touch(folder / "B.CUBE");
    touch(folder / "nested" / "c.CuBe");
    touch(folder / "nested" / "deeper" / "d.cube");
    touch(folder / "notes.txt");
    touch(folder / "look.look");

    std::string error;
    const std::vector<std::string> found = scanLutFolder(folder, error);
    CHECK(error.empty());
    CHECK(found.size() == 4);

    if (found.size() == 4) {
        CHECK(found[0].find("B.CUBE") != std::string::npos);
        CHECK(found[1].find("a.cube") != std::string::npos);
        CHECK(found[2].find("c.CuBe") != std::string::npos);
        CHECK(found[3].find("d.cube") != std::string::npos);
    }

    // A folder that does not exist: an error, no files, no exception.
    error.clear();
    CHECK(scanLutFolder(folder / "missing", error).empty());
    CHECK(!error.empty());

    // A still: its grade, and the pictures in files next to the project; the
    // small one of the gallery is 720 in height (OB-COLOR-007).
    Still still;
    still.name = "Still 1";
    still.colorNodes = source;

    const Id stillId = project.addStill(still).id;
    CHECK(stillId != InvalidId);
    CHECK(project.stills().size() == 1);

    int thumbnailWidth = 0;
    int thumbnailHeight = 0;
    core::stillThumbnailSize(1920, 1080, thumbnailWidth, thumbnailHeight);
    CHECK(thumbnailWidth == 1280);
    CHECK(thumbnailHeight >= 720);

    int thumbnailWidth4k = 0;
    int thumbnailHeight4k = 0;
    core::stillThumbnailSize(3840, 2160, thumbnailWidth4k, thumbnailHeight4k);
    CHECK(thumbnailWidth4k == 1280);
    CHECK(thumbnailHeight4k >= 720);

    project.setLutFolder("C:/luts/of/the/user");

    const Json json = project.toJson({});
    Project loaded;
    loaded.fromJson(Json::parse(json.dump()), {});

    CHECK(loaded.lutFolder() == "C:/luts/of/the/user");
    CHECK(loaded.stills().size() == 1);

    const Still* restored = loaded.findStill(stillId);
    CHECK(restored != nullptr);

    if (restored) {
        CHECK(restored->name == "Still 1");
        CHECK(restored->colorNodes.size() == 2);
        CHECK(restored->colorNodes[0].lut == "C:/luts/a.cube");
    }

    // The pictures of a still are PNG files next to the project, and a PNG
    // exported from a full frame keeps its size (OB-COLOR-007).
    const std::vector<uint8_t> rgba1920x1080((size_t)1920 * 1080 * 4);
    const std::vector<uint8_t> rgba3840x2160((size_t)3840 * 2160 * 4);
    const std::vector<uint8_t> png1080 = media::encodePng(rgba1920x1080.data(), 1920, 1080);
    const std::vector<uint8_t> png2160 = media::encodePng(rgba3840x2160.data(), 3840, 2160);
    const std::filesystem::path pngDir = std::filesystem::temp_directory_path() / "QuickEditTests" / "stillimages";
    std::filesystem::create_directories(pngDir);

    CHECK(core::writeFileBytes(pngDir / "still-3.png", png1080));
    int rw = 0;
    int rh = 0;
    CHECK(!media::readImage(pngDir / "still-3.png", rw, rh).empty());
    CHECK(rw == 1920);
    CHECK(rh == 1080);

    CHECK(core::writeFileBytes(pngDir / "still-4.png", png2160));
    CHECK(!media::readImage(pngDir / "still-4.png", rw, rh).empty());
    CHECK(rw == 3840);
    CHECK(rh == 2160);

    CHECK(core::readFileBytes(pngDir / "missing-still.png").empty());
    std::filesystem::remove_all(pngDir);

    // Removing one, then all.
    CHECK(loaded.removeStill(stillId));
    CHECK(loaded.stills().empty());
    CHECK(!loaded.removeStill(stillId));

    const Id second = loaded.addStill(still).id;
    CHECK(second != stillId);

    loaded.clearStills();
    CHECK(loaded.stills().empty());

    std::filesystem::remove_all(folder);
}


void testEffectPresets()
{
    CHECK(videoEffectInfo("grain") != nullptr);
    CHECK(videoEffectInfo("rgb_shift") != nullptr);
    CHECK(videoEffectInfo("crt") != nullptr);
    CHECK(videoEffectInfo("glitch") != nullptr);
    CHECK(videoEffectInfo("film_look") != nullptr);

    const EffectPreset* warm = effectPreset("warm_film");
    CHECK(warm != nullptr);
    CHECK(!warm->steps.empty());

    Id nextId = 100;
    const std::vector<VideoEffect> effects = effectsFromPreset(*warm, nextId);
    CHECK(effects.size() == warm->steps.size());
    CHECK(effects[0].type == "film_look");

    const std::filesystem::path path = std::filesystem::temp_directory_path() / "effexis-warm.effexis-preset.json";
    std::string error;
    CHECK(saveEffectPresetFile(path, *warm, error));

    EffectPreset loaded;
    CHECK(loadEffectPresetFile(path, loaded, error));
    CHECK(loaded.id == "warm_film");
    CHECK(loaded.steps.size() == warm->steps.size());

    std::error_code ec;
    std::filesystem::remove(path, ec);

    Project project;
    project.fromJson(Json::parse(R"({"format":"QuickEdit project","version":1,"nextId":1,"media":[],"sequence":{"id":1,"name":"S","width":1280,"height":720,"frameRate":{"num":30,"den":1},"sampleRate":48000,"videoTracks":[{"id":2,"name":"V1","type":"video","clips":[]}],"soundTracks":[{"id":3,"name":"S1","type":"sound","clips":[]}],"audioTracks":[],"subtitleTracks":[]}})"), {});
    const Json roundTrip = project.toJson({});
    CHECK(roundTrip["format"].toString() == "EffeXis project");
}


void testColorManagement()
{
    // The default of a new project: not managed, with the default spaces and
    // gammas.
    Project project;
    const ColorManagement defaultManagement = project.colorManagement();
    CHECK(!defaultManagement.managed);
    CHECK(defaultManagement.timeline.space == ColorSpace::Rec709);
    CHECK(defaultManagement.timeline.gamma == ColorGamma::Gamma24);
    CHECK(defaultManagement.output.space == ColorSpace::Rec709);
    CHECK(defaultManagement.output.gamma == ColorGamma::Gamma24);
    CHECK(defaultManagement.display.space == ColorSpace::Rec709);
    CHECK(defaultManagement.display.gamma == ColorGamma::Gamma24);

    // The not managed mode keeps the picture as it is (OB-COLOR-009).
    float in[3] = { 0.5f, 0.25f, 0.125f };
    float out[3] = { 0.0f, 0.0f, 0.0f };
    CHECK(colorTransform(defaultManagement, ColorSpace::Rec709, ColorGamma::Gamma24, ColorSpace::Rec2020, ColorGamma::Gamma24, in, out));
    CHECK(out[0] == in[0]);
    CHECK(out[1] == in[1]);
    CHECK(out[2] == in[2]);

    ColorManagement management = defaultManagement;
    management.managed = true;

    // The same space and gamma: identity.
    CHECK(colorTransform(management, ColorSpace::Rec709, ColorGamma::Gamma24, ColorSpace::Rec709, ColorGamma::Gamma24, in, out));
    CHECK(std::abs(out[0] - in[0]) < 1e-6f);
    CHECK(std::abs(out[1] - in[1]) < 1e-6f);
    CHECK(std::abs(out[2] - in[2]) < 1e-6f);

    // The gamma of the transform: from Gamma 2.2 to Gamma 2.4 a picture
    // changes.
    CHECK(colorTransform(management, ColorSpace::Rec709, ColorGamma::Gamma22, ColorSpace::Rec709, ColorGamma::Gamma24, in, out));
    CHECK(out[0] != in[0]);

    // The round trip through another space: the same picture comes back.
    float converted[3];
    CHECK(colorTransform(management, ColorSpace::Rec709, ColorGamma::Gamma24, ColorSpace::Rec2020, ColorGamma::Gamma24, in, converted));
    float back[3];
    CHECK(colorTransform(management, ColorSpace::Rec2020, ColorGamma::Gamma24, ColorSpace::Rec709, ColorGamma::Gamma24, converted, back));
    CHECK(std::abs(back[0] - in[0]) < 1e-4f);
    CHECK(std::abs(back[1] - in[1]) < 1e-4f);
    CHECK(std::abs(back[2] - in[2]) < 1e-4f);

    // The spaces and gammas of the chain: the timeline is Rec.2020 with Gamma
    // 2.2, the output P3-D65 with Gamma 2.6, the display sRGB with sRGB.
    management.timeline.space = ColorSpace::Rec2020;
    management.timeline.gamma = ColorGamma::Gamma22;
    management.output.space = ColorSpace::P3D65;
    management.output.gamma = ColorGamma::Gamma26;
    management.display.space = ColorSpace::Srgb;
    management.display.gamma = ColorGamma::Srgb;

    // The color management is remembered with the project, and the round trip
    // of the file keeps it.
    CHECK(management.timeline.space == ColorSpace::Rec2020);
    CHECK(management.timeline.gamma == ColorGamma::Gamma22);
    CHECK(management.output.space == ColorSpace::P3D65);
    CHECK(management.output.gamma == ColorGamma::Gamma26);
    CHECK(management.display.space == ColorSpace::Srgb);
    CHECK(management.display.gamma == ColorGamma::Srgb);

    const Json json = project.toJson({});
    CHECK(json["colorScience"].toString() == "unmanaged");
    CHECK(json["timelineColorSpace"].toString() == "rec709");
    CHECK(json["timelineGamma"].toString() == "gamma24");

    Project managedProject;
    ColorManagement managed = defaultManagement;
    managed.managed = true;
    managed.timeline.space = ColorSpace::Rec2020;
    managed.timeline.gamma = ColorGamma::Gamma22;
    managed.output.space = ColorSpace::P3D65;
    managed.output.gamma = ColorGamma::Gamma26;
    managed.display.space = ColorSpace::Srgb;
    managed.display.gamma = ColorGamma::Srgb;
    managedProject.setColorManagement(managed);
    const Json managedJson = managedProject.toJson({});
    CHECK(managedJson["colorScience"].toString() == "managed");
    CHECK(managedJson["timelineColorSpace"].toString() == "rec2020");
    CHECK(managedJson["timelineGamma"].toString() == "gamma22");
    CHECK(managedJson["outputColorSpace"].toString() == "p3d65");
    CHECK(managedJson["outputGamma"].toString() == "gamma26");
    CHECK(managedJson["displayColorSpace"].toString() == "srgb");
    CHECK(managedJson["displayGamma"].toString() == "srgb");

    Project reloaded;
    reloaded.fromJson(Json::parse(managedJson.dump()), {});
    const ColorManagement reloadedManagement = reloaded.colorManagement();
    CHECK(reloadedManagement.managed);
    CHECK(reloadedManagement.timeline.space == ColorSpace::Rec2020);
    CHECK(reloadedManagement.timeline.gamma == ColorGamma::Gamma22);
    CHECK(reloadedManagement.output.space == ColorSpace::P3D65);
    CHECK(reloadedManagement.output.gamma == ColorGamma::Gamma26);
    CHECK(reloadedManagement.display.space == ColorSpace::Srgb);
    CHECK(reloadedManagement.display.gamma == ColorGamma::Srgb);

    // The file version of the new projects, and the upgrade of the old ones:
    // a project without the fields reads as not managed.
    CHECK(Project::FileVersion == 2);
    Project old;
    old.fromJson(Json::parse(R"({"format":"EffeXis project","version":1,"nextId":1,"media":[],"sequence":{"id":1,"name":"S","width":1280,"height":720,"frameRate":{"num":30,"den":1},"sampleRate":48000,"videoTracks":[{"id":2,"name":"V1","type":"video","clips":[]}],"soundTracks":[{"id":3,"name":"S1","type":"sound","clips":[]}],"audioTracks":[],"subtitleTracks":[]}})"), {});
    CHECK(!old.colorManagement().managed);
}


// OB-COLOR-009, phases 1 and 2: the spaces, the transfer functions of the HDR,
// the tone and gamut mapping, the entry of a clip and the output of a render.
void testColorSpacesAndHdr()
{
    // BT.2087: Rec.709 to Rec.2020, the matrix of the standard (tolerance
    // 1e-3).
    float matrix[9];
    CHECK(colorTransformMatrix(ColorSpace::Rec709, ColorSpace::Rec2020, matrix));
    const float published[9] = {
        0.6274f, 0.3293f, 0.0433f,
        0.0691f, 0.9195f, 0.0114f,
        0.0164f, 0.0880f, 0.8956f
    };
    for (int i = 0; i < 9; i++) {
        CHECK(std::abs(matrix[i] - published[i]) < 1e-3f);
    }

    // White stays white in every pair of spaces.
    const ColorSpace spaces[5] = { ColorSpace::Linear, ColorSpace::Srgb, ColorSpace::Rec709, ColorSpace::Rec2020, ColorSpace::P3D65 };
    for (ColorSpace from : spaces) {
        for (ColorSpace to : spaces) {
            float m[9];
            CHECK(colorTransformMatrix(from, to, m));
            for (int row = 0; row < 3; row++) {
                CHECK(std::abs(m[row * 3] + m[row * 3 + 1] + m[row * 3 + 2] - 1.f) < 1e-4f);
            }
        }
    }

    // The round trip of each pair of spaces and of transfer functions comes
    // back within 1/1024 (a color inside the gamut of all of them).
    const ColorGamma gammas[7] = { ColorGamma::Linear, ColorGamma::Gamma22, ColorGamma::Gamma24, ColorGamma::Gamma26, ColorGamma::Srgb, ColorGamma::Pq, ColorGamma::Hlg };
    const float samples[4][3] = { { 0.5f, 0.25f, 0.125f }, { 0.9f, 0.8f, 0.7f }, { 0.05f, 0.4f, 0.3f }, { 0.2f, 0.2f, 0.2f } };

    ColorManagement management;
    management.managed = true;

    int roundTripFailures = 0;

    for (ColorSpace a : spaces) {
        for (ColorSpace b : spaces) {
            for (ColorGamma ga : gammas) {
                for (ColorGamma gb : gammas) {
                    for (const auto& sample : samples) {
                        // A color of Rec.709, in the space and gamma of a.
                        float start[3];
                        CHECK(colorTransform(management, ColorSpace::Rec709, ColorGamma::Gamma24, a, ga, sample, start));

                        float there[3];
                        float back[3];
                        CHECK(colorTransform(management, a, ga, b, gb, start, there));
                        CHECK(colorTransform(management, b, gb, a, ga, there, back));

                        for (int i = 0; i < 3; i++) {
                            if (!(std::abs(back[i] - start[i]) < 1.f / 1024.f)) {
                                if (roundTripFailures++ < 5) {
                                    std::printf("round trip %s/%s -> %s/%s: %f vs %f\n", colorSpaceName(a).c_str(), colorGammaName(ga).c_str(), colorSpaceName(b).c_str(), colorGammaName(gb).c_str(), back[i], start[i]);
                                }
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    CHECK(roundTripFailures == 0);

    // PQ (SMPTE ST 2084, BT.2100): known points of the curve, 1.0 being the
    // diffuse white of 203 nits.
    {
        const auto pqSignalOf = [](float nits) {
            const float linear[3] = { nits / DiffuseWhiteNits, nits / DiffuseWhiteNits, nits / DiffuseWhiteNits };
            float signal[3];
            transferEncode(ColorGamma::Pq, ColorSpace::Rec2020, linear, signal);
            return signal[0];
        };

        CHECK(std::abs(pqSignalOf(100.f) - 0.5081f) < 1e-3f);
        CHECK(std::abs(pqSignalOf(203.f) - 0.5807f) < 1e-3f);
        CHECK(std::abs(pqSignalOf(1000.f) - 0.7518f) < 1e-3f);
        CHECK(std::abs(pqSignalOf(10000.f) - 1.f) < 1e-4f);
        // The curve of the standard does not end exactly at 0 (about 7e-7).
        CHECK(pqSignalOf(0.f) < 1e-5f);

        const float peak[3] = { 1.f, 1.f, 1.f };
        float linear[3];
        transferDecode(ColorGamma::Pq, ColorSpace::Rec2020, peak, linear);
        CHECK(std::abs(linear[0] * DiffuseWhiteNits - 10000.f) < 1.f);
    }

    // HLG (BT.2100): the signal 0.5 is a scene light of 1/12, the full
    // signal is the 1000 nits of the nominal display, and the signal 0.75 is
    // the reference white of the BT.2408 (203 nits).
    {
        const float half[3] = { 0.5f, 0.5f, 0.5f };
        float scene[3];
        transferDecode(ColorGamma::Hlg, ColorSpace::Rec2020, half, scene);
        // Display light of a grey of scene light 1/12: 1000 * (1/12)^1.2.
        CHECK(std::abs(scene[0] * DiffuseWhiteNits - 1000.f * std::pow(1.f / 12.f, 1.2f)) < 0.05f);

        const float full[3] = { 1.f, 1.f, 1.f };
        transferDecode(ColorGamma::Hlg, ColorSpace::Rec2020, full, scene);
        CHECK(std::abs(scene[0] * DiffuseWhiteNits - 1000.f) < 1.f);

        const float white[3] = { 0.75f, 0.75f, 0.75f };
        transferDecode(ColorGamma::Hlg, ColorSpace::Rec2020, white, scene);
        CHECK(std::abs(scene[0] * DiffuseWhiteNits - DiffuseWhiteNits) < 2.f);

        // And back.
        float signal[3];
        transferEncode(ColorGamma::Hlg, ColorSpace::Rec2020, scene, signal);
        CHECK(std::abs(signal[0] - 0.75f) < 1e-4f);
    }

    // The sRGB curve of the IEC 61966-2-1: 0.5 of the signal is 0.2140 linear.
    {
        const float half[3] = { 0.5f, 0.5f, 0.5f };
        float linear[3];
        transferDecode(ColorGamma::Srgb, ColorSpace::Srgb, half, linear);
        CHECK(std::abs(linear[0] - 0.2140f) < 1e-3f);
    }

    // The tone mapping (BT.2390): the peak of the source goes to the peak of
    // the target, what is under the knee does not move, and the curve rises.
    CHECK(std::abs(toneMapNits(1000.f, 1000.f, 203.f) - 203.f) < 1.f);
    CHECK(std::abs(toneMapNits(50.f, 1000.f, 203.f) - 50.f) < 0.1f);
    CHECK(toneMapNits(500.f, 1000.f, 203.f) < 203.f);
    CHECK(toneMapNits(500.f, 1000.f, 203.f) > toneMapNits(300.f, 1000.f, 203.f));
    // A target as high as the source: nothing changes.
    CHECK(toneMapNits(800.f, 1000.f, 1000.f) == 800.f);

    {
        ColorTransformSpec spec;
        spec.from = { ColorSpace::Rec2020, ColorGamma::Linear };
        spec.to = { ColorSpace::Rec2020, ColorGamma::Linear };

        const float bright[3] = { 1000.f / DiffuseWhiteNits, 500.f / DiffuseWhiteNits, 100.f / DiffuseWhiteNits };
        float out[3];

        // Off: nothing changes.
        CHECK(colorTransformPixel(spec, bright, out));
        CHECK(std::abs(out[0] - bright[0]) < 1e-6f && std::abs(out[1] - bright[1]) < 1e-6f && std::abs(out[2] - bright[2]) < 1e-6f);

        // On: the peak channel at the peak of the target, the ratios kept.
        spec.toneMapping = true;
        spec.toneInputNits = 1000.f;
        spec.toneOutputNits = 203.f;
        CHECK(colorTransformPixel(spec, bright, out));
        CHECK(std::abs(out[0] - 1.f) < 0.01f);
        CHECK(std::abs(out[1] / out[0] - bright[1] / bright[0]) < 1e-4f);

        // The gamut mapping: green of Rec.2020 in Rec.709 has negative
        // channels. None keeps them, the clip takes them to 0, the
        // compression keeps the luminance and ends inside the gamut.
        ColorTransformSpec gamut;
        gamut.from = { ColorSpace::Rec2020, ColorGamma::Linear };
        gamut.to = { ColorSpace::Rec709, ColorGamma::Linear };
        const float green[3] = { 0.f, 1.f, 0.f };

        CHECK(colorTransformPixel(gamut, green, out));
        CHECK(out[0] < 0.f && out[2] < 0.f);
        const float luminanceBefore = 0.2126f * out[0] + 0.7152f * out[1] + 0.0722f * out[2];

        gamut.gamut = GamutMapping::Clip;
        CHECK(colorTransformPixel(gamut, green, out));
        CHECK(out[0] == 0.f && out[2] == 0.f && out[1] > 0.f);

        gamut.gamut = GamutMapping::Compress;
        CHECK(colorTransformPixel(gamut, green, out));
        CHECK(out[0] >= 0.f && out[1] >= 0.f && out[2] >= 0.f);
        CHECK(std::abs(0.2126f * out[0] + 0.7152f * out[1] + 0.0722f * out[2] - luminanceBefore) < 1e-3f);
    }

    // The entry of a clip (OB-COLOR-009c): it follows the project, the media
    // or the choice of the user; a media that declares nothing follows the
    // project.
    {
        ColorManagement project;
        project.managed = true;
        project.timeline = { ColorSpace::Rec709, ColorGamma::Gamma24 };

        ClipColorInput input;
        ColorSpaceGamma entry = resolveClipInput(project, input, "bt2020", "smpte2084");
        CHECK(entry.space == ColorSpace::Rec709 && entry.gamma == ColorGamma::Gamma24);

        input.mode = ColorInputMode::Media;
        entry = resolveClipInput(project, input, "bt2020", "smpte2084");
        CHECK(entry.space == ColorSpace::Rec2020 && entry.gamma == ColorGamma::Pq);
        entry = resolveClipInput(project, input, "bt2020", "arib-std-b67");
        CHECK(entry.space == ColorSpace::Rec2020 && entry.gamma == ColorGamma::Hlg);
        entry = resolveClipInput(project, input, "smpte432", "iec61966-2-1");
        CHECK(entry.space == ColorSpace::P3D65 && entry.gamma == ColorGamma::Srgb);

        // Nothing declared: the project.
        entry = resolveClipInput(project, input, "", "");
        CHECK(entry.space == project.timeline.space && entry.gamma == project.timeline.gamma);

        // Only the primaries declared: the transfer follows the project.
        entry = resolveClipInput(project, input, "bt2020", "");
        CHECK(entry.space == ColorSpace::Rec2020 && entry.gamma == project.timeline.gamma);

        // A name this program does not know: the project.
        entry = resolveClipInput(project, input, "film", "log100");
        CHECK(entry.space == project.timeline.space && entry.gamma == project.timeline.gamma);

        input.mode = ColorInputMode::Manual;
        input.manual = { ColorSpace::P3D65, ColorGamma::Gamma26 };
        entry = resolveClipInput(project, input, "bt2020", "smpte2084");
        CHECK(entry.space == ColorSpace::P3D65 && entry.gamma == ColorGamma::Gamma26);
    }

    // The project keeps all of it: the mapping, the render output, the entry
    // of a clip and what the media declares.
    {
        Project project;
        const Id media = project.importMedia("C:/media/hdr.mov");
        const Id clipId = project.addClip(media, project.sequence().videoTracks[0].id, 0);
        CHECK(clipId != InvalidId);

        MediaItem* item = project.findMedia(media);
        CHECK(item != nullptr);
        if (item) {
            item->colorPrimaries = "bt2020";
            item->colorTransfer = "smpte2084";
        }

        Clip* clip = project.findClip(clipId);
        CHECK(clip != nullptr);
        if (clip) {
            clip->colorInput.mode = ColorInputMode::Manual;
            clip->colorInput.manual = { ColorSpace::P3D65, ColorGamma::Hlg };
        }

        ColorManagement withMapping;
        withMapping.managed = true;
        withMapping.toneMapping = true;
        withMapping.toneInputNits = 4000.f;
        withMapping.toneOutputNits = 600.f;
        withMapping.gamut = GamutMapping::Compress;
        withMapping.renderOverride = true;
        withMapping.renderOutput = { ColorSpace::Rec2020, ColorGamma::Pq };
        project.setColorManagement(withMapping);

        // The render uses its own output, the project keeps its one.
        CHECK(withMapping.renderTarget().space == ColorSpace::Rec2020);
        CHECK(withMapping.output.space == ColorSpace::Rec709);

        Project loaded;
        loaded.fromJson(Json::parse(project.toJson({}).dump()), {});

        const ColorManagement restored = loaded.colorManagement();
        CHECK(restored.managed);
        CHECK(restored.toneMapping);
        CHECK(restored.toneInputNits == 4000.f && restored.toneOutputNits == 600.f);
        CHECK(restored.gamut == GamutMapping::Compress);
        CHECK(restored.renderOverride);
        CHECK(restored.renderOutput.space == ColorSpace::Rec2020 && restored.renderOutput.gamma == ColorGamma::Pq);
        CHECK(restored.output.space == ColorSpace::Rec709 && restored.output.gamma == ColorGamma::Gamma24);

        const Clip* restoredClip = loaded.findClip(clipId);
        CHECK(restoredClip != nullptr);
        if (restoredClip) {
            CHECK(restoredClip->colorInput.mode == ColorInputMode::Manual);
            CHECK(restoredClip->colorInput.manual.space == ColorSpace::P3D65 && restoredClip->colorInput.manual.gamma == ColorGamma::Hlg);
        }

        const MediaItem* restoredItem = loaded.findMedia(media);
        CHECK(restoredItem != nullptr);
        if (restoredItem) {
            CHECK(restoredItem->colorPrimaries == "bt2020" && restoredItem->colorTransfer == "smpte2084");
        }

        // A project without any of it: the defaults.
        Project plain;
        const Json plainJson = plain.toJson({});
        CHECK(!plainJson.contains("toneMapping") && !plainJson.contains("gamutMapping") && !plainJson.contains("renderOverride"));
        Project plainLoaded;
        plainLoaded.fromJson(Json::parse(plainJson.dump()), {});
        CHECK(!plainLoaded.colorManagement().toneMapping);
        CHECK(plainLoaded.colorManagement().gamut == GamutMapping::None);
        CHECK(!plainLoaded.colorManagement().renderOverride);
    }

    // The not managed mode changes no pixel, whatever the mapping asks.
    {
        ColorManagement unmanaged;
        unmanaged.toneMapping = true;
        unmanaged.gamut = GamutMapping::Compress;
        const float in[3] = { 0.9f, 0.1f, 0.4f };
        float out[3];
        CHECK(colorTransform(unmanaged, ColorSpace::Rec709, ColorGamma::Gamma24, ColorSpace::Rec2020, ColorGamma::Pq, in, out));
        CHECK(out[0] == in[0] && out[1] == in[1] && out[2] == in[2]);
    }
}

// OB-COLOR-009e and the ACES mode: OpenColorIO configs, OCIO nodes baked in
// LUTs, the ACES versions, the entry (IDT) and the output (ODT).
void testOcioAndAces()
{
    CHECK(ocioAvailable());

    // A config that does not exist: an error, no exception, no LUT.
    {
        const OcioInfo missing = ocioDescribe("C:/QuickEditTests/does-not-exist/config.ocio");
        CHECK(!missing.ok);
        CHECK(!missing.error.empty());

        std::string error;
        const Lut lut = ocioBakeColorSpace("C:/QuickEditTests/does-not-exist/config.ocio", "a", "b", 17, error);
        CHECK(!lut.valid());
        CHECK(!error.empty());

        float in[3] = { 0.5f, 0.5f, 0.5f };
        float out[3];
        std::string transformError;
        CHECK(!ocioTransformRgb("C:/QuickEditTests/does-not-exist/config.ocio", "a", "b", in, out, transformError));
        CHECK(!transformError.empty());

        // A built-in config that does not exist too.
        CHECK(!ocioDescribe("ocio://no-such-config").ok);
    }

    // The default config, and the configs of the two ACES versions.
    const OcioInfo defaults = ocioDescribe("ocio://default");
    CHECK(defaults.ok);
    CHECK(!defaults.colorSpaces.empty());

    // ACES 2.0 has no built-in config in OpenColorIO 2.4: without its config
    // file the mode says so (an error, no exception).
    {
        CHECK(acesConfigName(20).empty());
        ColorManagement noFile;
        noFile.managed = true;
        noFile.aces = true;
        noFile.acesVersion = 20;
        std::string error;
        CHECK(!acesBakeOutput(noFile, 17, error).valid());
        CHECK(!error.empty());
        std::string inputError;
        CHECK(!acesBakeInput(noFile, "", 17, inputError).valid());
        CHECK(!inputError.empty());
    }

    for (int version : { 13 }) {
        const OcioInfo info = ocioDescribe(acesConfigName(version));
        if (!info.ok) std::printf("ACES %d: %s\n", version, info.error.c_str());
        CHECK(info.ok);

        const auto has = [&](const char* name) { return std::find(info.colorSpaces.begin(), info.colorSpaces.end(), name) != info.colorSpaces.end(); };
        CHECK(has("ACEScct"));
        CHECK(has("ACEScc"));
        CHECK(has("ACES2065-1"));
        CHECK(has("ACEScg"));
        CHECK(!info.displays.empty());
        CHECK(!info.defaultDisplay.empty() && !info.defaultView.empty());
    }

    // ACEScct of the 18% grey of ACES2065-1: 0.4135884 (the specification of
    // the ACEScct, S-2016-001).
    {
        const float grey[3] = { 0.18f, 0.18f, 0.18f };
        float out[3];
        std::string error;
        CHECK(ocioTransformRgb(acesConfigName(13), "ACES2065-1", "ACEScct", grey, out, error));
        CHECK(std::abs(out[0] - 0.4135884f) < 1e-3f);

        // And the way back, for several colors, within 1/1024.
        const float samples[3][3] = { { 0.18f, 0.18f, 0.18f }, { 0.5f, 0.1f, 0.02f }, { 0.01f, 0.4f, 0.8f } };
        for (const auto& sample : samples) {
            float cct[3];
            float back[3];
            CHECK(ocioTransformRgb(acesConfigName(13), "ACES2065-1", "ACEScct", sample, cct, error));
            CHECK(ocioTransformRgb(acesConfigName(13), "ACEScct", "ACES2065-1", cct, back, error));
            for (int i = 0; i < 3; i++) CHECK(std::abs(back[i] - sample[i]) < 1.f / 1024.f);
        }
    }

    // A baked transform follows the transform: a matrix in a 65 point LUT.
    {
        std::string error;
        const Lut lut = ocioBakeColorSpace(acesConfigName(13), "Linear Rec.709 (sRGB)", "ACEScg", 65, error);
        if (!lut.valid()) std::printf("bake: %s\n", error.c_str());
        CHECK(lut.valid());
        CHECK(lut.size3D == 65);
        CHECK(lut.entries.size() == (size_t)65 * 65 * 65 * 3);

        const float pixel[3] = { 0.3f, 0.6f, 0.1f };
        float expected[3];
        CHECK(ocioTransformRgb(acesConfigName(13), "Linear Rec.709 (sRGB)", "ACEScg", pixel, expected, error));
        const std::array<float, 3> baked = lut.apply({ pixel[0], pixel[1], pixel[2] }, LutInterpolation::Tetrahedral);
        for (int i = 0; i < 3; i++) CHECK(std::abs(baked[i] - expected[i]) < 2e-3f);

        // A color space that does not exist: an error, no LUT.
        std::string missingError;
        CHECK(!ocioBakeColorSpace(acesConfigName(13), "Linear Rec.709 (sRGB)", "No such space", 17, missingError).valid());
        CHECK(!missingError.empty());
    }

    // The ACES mode: IDT, working space and ODT (ACES 1.3).
    for (int version : { 13 }) {
        ColorManagement management;
        management.managed = true;
        management.aces = true;
        management.acesVersion = version;

        CHECK(acesWorkingSpace(management) == "ACEScct");
        management.acesCc = true;
        CHECK(acesWorkingSpace(management) == "ACEScc");
        management.acesCc = false;

        std::string error;
        const Lut idt = acesBakeInput(management, "", 17, error);
        if (!idt.valid()) std::printf("IDT %d: %s\n", version, error.c_str());
        CHECK(idt.valid());

        const Lut odt = acesBakeOutput(management, 17, error);
        if (!odt.valid()) std::printf("ODT %d: %s\n", version, error.c_str());
        CHECK(odt.valid());

        // The output of the ODT stays in [0, 1] and keeps the order of the
        // greys.
        if (odt.valid()) {
            const std::array<float, 3> dark = odt.apply({ 0.2f, 0.2f, 0.2f }, LutInterpolation::Tetrahedral);
            const std::array<float, 3> bright = odt.apply({ 0.6f, 0.6f, 0.6f }, LutInterpolation::Tetrahedral);
            CHECK(dark[0] < bright[0]);
            CHECK(bright[0] <= 1.001f && dark[0] >= -0.001f);
        }

        // An IDT that does not exist: an error, no LUT.
        std::string idtError;
        CHECK(!acesBakeInput(management, "No such input", 17, idtError).valid());
        CHECK(!idtError.empty());

        // The Reference Gamut Compression, when the config has its look: it
        // changes a saturated color.
        const OcioInfo info = ocioDescribe(acesConfigName(version));
        if (!acesGamutCompressionLook(info).empty()) {
            ColorManagement compressed = management;
            compressed.acesGamutCompression = true;
            const Lut withRgc = acesBakeInput(compressed, "ACEScg", 17, error);
            const Lut without = acesBakeInput(management, "ACEScg", 17, error);
            CHECK(withRgc.valid() && without.valid());
            if (withRgc.valid() && without.valid()) {
                const std::array<float, 3> a = withRgc.apply({ 0.6f, 0.9f, 0.0f }, LutInterpolation::Tetrahedral);
                const std::array<float, 3> b = without.apply({ 0.6f, 0.9f, 0.0f }, LutInterpolation::Tetrahedral);
                CHECK(a != b);
            }
        }
        else {
            std::printf("ACES %d: the config has no gamut compression look\n", version);
        }
    }

    // The IDT from what the media declares.
    {
        ColorManagement management;
        management.managed = true;
        management.aces = true;
        CHECK(acesInputFromMedia(management, "bt2020", "smpte2084") == "Rec.2100-PQ - Display");
        CHECK(acesInputFromMedia(management, "bt709", "iec61966-2-1") == "sRGB Encoded Rec.709 (sRGB)");
        CHECK(acesInputFromMedia(management, "bt2020", "linear") == "Linear Rec.2020");
        CHECK(acesInputFromMedia(management, "", "") == "Rec.1886 Rec.709 - Display");
        CHECK(acesDefaultInput(management) == "Rec.1886 Rec.709 - Display");
        management.acesInput = "ACEScg";
        CHECK(acesInputFromMedia(management, "", "") == "ACEScg");
    }

    // The project keeps the ACES mode, the OCIO config, the IDT of a clip and
    // the OCIO nodes.
    {
        Project project;
        const Id media = project.importMedia("C:/media/log.mov");
        const Id clipId = project.addClip(media, project.sequence().videoTracks[0].id, 0);
        Clip* clip = project.findClip(clipId);
        CHECK(clip != nullptr);

        if (clip) {
            clip->colorInput.mode = ColorInputMode::Manual;
            clip->colorInput.acesSpace = "ACEScg";

            ColorNode node = makeColorNode();
            node.ocioFrom = "ACEScg";
            node.ocioTo = "sRGB Encoded Rec.709 (sRGB)";
            node.ocioInverse = true;
            clip->colorNodes.push_back(node);
        }

        ColorManagement management;
        management.managed = true;
        management.aces = true;
        management.acesVersion = 20;
        management.acesCc = true;
        management.acesInput = "Rec.1886 Rec.709 - Display";
        management.acesDisplay = "sRGB - Display";
        management.acesView = "ACES 2.0 - SDR 100 nits (Rec.709)";
        management.acesGamutCompression = true;
        management.ocioConfig = "C:/configs/studio.ocio";
        project.setColorManagement(management);

        CHECK(project.clipAcesInput(*project.findClip(clipId)) == "ACEScg");

        Project loaded;
        loaded.fromJson(Json::parse(project.toJson({}).dump()), {});

        const ColorManagement restored = loaded.colorManagement();
        CHECK(restored.managed && restored.aces);
        CHECK(restored.acesVersion == 20 && restored.acesCc);
        CHECK(restored.acesInput == "Rec.1886 Rec.709 - Display");
        CHECK(restored.acesDisplay == "sRGB - Display" && restored.acesView == "ACES 2.0 - SDR 100 nits (Rec.709)");
        CHECK(restored.acesGamutCompression);
        CHECK(restored.ocioConfig == "C:/configs/studio.ocio");

        const Clip* restoredClip = loaded.findClip(clipId);
        CHECK(restoredClip != nullptr);
        if (restoredClip) {
            CHECK(restoredClip->colorInput.acesSpace == "ACEScg");
            CHECK(restoredClip->colorNodes.size() == 1);
            if (restoredClip->colorNodes.size() == 1) {
                CHECK(restoredClip->colorNodes[0].ocioFrom == "ACEScg");
                CHECK(restoredClip->colorNodes[0].ocioTo == "sRGB Encoded Rec.709 (sRGB)");
                CHECK(restoredClip->colorNodes[0].ocioInverse);
            }
        }

        // A project without any of it: not ACES.
        Project plain;
        Project plainLoaded;
        plainLoaded.fromJson(Json::parse(plain.toJson({}).dump()), {});
        CHECK(!plainLoaded.colorManagement().aces && !plainLoaded.colorManagement().managed);
        CHECK(plainLoaded.colorManagement().ocioConfig.empty());
    }
}


} // namespace


int main()
{
    testTime();
    testJson();
    testProjectEdits();
    testSaveLoadAndHistory();
    testRippleDelete();
    testOverwrite();
    testAudioStreams();
    testMediaFolders();
    testSequences();
    testSubtitles();
    testAnimation();
    testTextAndFreeze();
    testTransitions();
    testSequenceResize();
    testShaderKinds();
    testCopyPaste();
    testTextEditing();
    testSpeedAndTracks();
    testLoudness();
    testEffectPresets();
    testGradesAndStills();
    testLutParsing();
    testLutInterpolation();
    testLutIdentity();
    testColorNodes();
    testColorManagement();
    testColorSpacesAndHdr();
    testOcioAndAces();

    try {
        testDecodeAndMix();
    }
    catch (const std::exception& e) {
        std::printf("testDecodeAndMix: %s\n", e.what());
        failures++;
    }

    if (failures == 0) {
        std::printf("All core tests passed\n");
    }

    return failures == 0 ? 0 : 1;
}