#pragma once
// What happens to a finished file before it counts as completed: a pipeline of steps
// (verify the checksum, unpack an archive, ...) run one after the other. A step's work runs
// on the engine's post threads; when it ends it reports through TaskEvents::stepDone and the
// engine asks it for the outcome. Meanwhile the download shows the "Extracting" state with
// the step's phase and progress.
//
// A step type is any class satisfying the PostStep concept; they are held in a std::variant
// (AnyPostStep). Adding a step means writing such a class, adding it to AnyPostStep and to
// makePostSteps().
#include <atomic>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <variant>

#include "fdl/util/SpeedMeter.hpp"

namespace fdl {

class TaskEvents;
class WorkerPool;
struct Settings;
struct Task;

struct PostContext {
    WorkerPool& post;
    TaskEvents& events;
    const Settings& settings;
};

struct StepOutcome {
    bool ok = true;
    std::string error;        // when !ok
    bool redownload = false;  // when !ok: the file itself is wrong - resuming downloads it again
};

template <class S>
concept PostStep = requires(S& s, Task& t, PostContext& ctx, std::chrono::steady_clock::time_point now) {
    { s.start(t, ctx) } -> std::same_as<void>;      // set up t.extract, submit the work
    { s.progress(t, now) } -> std::same_as<void>;   // copy progress into t.extract (display only)
    { s.finish(t) } -> std::same_as<StepOutcome>;   // after stepDone, on the network thread
    { s.cancel() } -> std::same_as<void>;           // the download goes away
};

// Hashes the file and compares it with the expected checksum.
class VerifyStep {
public:
    void start(Task& t, PostContext& ctx);
    void progress(Task& t, std::chrono::steady_clock::time_point now);
    StepOutcome finish(Task& t);
    void cancel();

private:
    struct Job;
    std::shared_ptr<Job> job_;  // shared with the post thread
    SpeedMeter meter_;
    std::string invalid_;  // the checksum couldn't be parsed
};

// Unpacks an archive next to it (libarchive; zip entries in parallel). A failed extraction
// doesn't fail the download - the archive is fine - it is reported in t.extract.error.
class ExtractStep {
public:
    explicit ExtractStep(int threads, bool deleteArchive) : threads_(threads), deleteArchive_(deleteArchive) {}
    void start(Task& t, PostContext& ctx);
    void progress(Task& t, std::chrono::steady_clock::time_point now);
    StepOutcome finish(Task& t);
    void cancel();

private:
    struct Job;
    std::shared_ptr<Job> job_;
    SpeedMeter meter_;
    int threads_;
    bool deleteArchive_;
};

static_assert(PostStep<VerifyStep>);
static_assert(PostStep<ExtractStep>);

struct AnyPostStep : std::variant<VerifyStep, ExtractStep> {
    using variant::variant;
};

// The steps a finished download needs, in order: the checksum if one was given, extraction
// for archives when the settings ask for it.
std::deque<AnyPostStep> makePostSteps(const Task& t, const Settings& settings);

}  // namespace fdl
