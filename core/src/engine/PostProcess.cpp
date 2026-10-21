#include "fdl/engine/PostProcess.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <stop_token>
#include <thread>

#include "fdl/engine/Task.hpp"
#include "fdl/engine/TaskEvents.hpp"
#include "fdl/engine/WorkerPool.hpp"
#include "fdl/model/Settings.hpp"
#include "fdl/util/Checksum.hpp"
#include "fdl/util/Extract.hpp"

namespace fs = std::filesystem;

namespace fdl {

// ---- VerifyStep --------------------------------------------------------------------------

struct VerifyStep::Job {
    ChecksumSpec expected;
    std::atomic<bool> cancel{false};
    std::atomic<std::int64_t> bytes{0};
    std::optional<DigestHex> digest;
};

void VerifyStep::start(Task& t, PostContext& ctx) {
    auto spec = parseChecksum(t.req.checksum);
    auto report = [id = t.req.id, gen = t.generation, &events = ctx.events] {
        events.deliver(id, gen, [&events](Task& task) { events.stepDone(task); });
    };
    if (!spec) {
        invalid_ = "not a valid checksum: " + t.req.checksum;
        return report();
    }
    job_ = std::make_shared<Job>();
    job_->expected = *spec;
    t.extract = ExtractInfo{};
    t.extract.active = true;
    t.extract.phase = "Verifying checksum";
    t.extract.total = t.visit([](const auto& tr) { return tr.finalSize(); });
    t.extract.current = t.paths.final.filename().string();
    t.extract.destDir = t.paths.final.parent_path().string();
    ctx.post.submit([job = job_, file = t.paths.final, report](const std::stop_token& stop) {
        std::stop_callback onStop(stop, [&] { job->cancel = true; });
        job->digest = fileDigest(file, job->expected.algorithm, &job->bytes, &job->cancel);
        report();
    });
}

void VerifyStep::progress(Task& t, std::chrono::steady_clock::time_point now) {
    if (!job_) return;
    t.extract.done = job_->bytes;
    meter_.sample(t.extract.done, now);
    t.extract.speed = meter_.bytesPerSecond();
}

StepOutcome VerifyStep::finish(Task& t) {
    if (!job_) return {false, invalid_, false};
    t.extract = ExtractInfo{};
    const ChecksumSpec& want = job_->expected;
    if (job_->digest && *job_->digest == want.hex) return {};
    if (!job_->digest) return {false, "cannot read the file to verify its checksum", true};
    return {false,
            std::format("checksum mismatch ({}): expected {}, got {}", hashAlgorithmName(want.algorithm), want.hex.view(),
                        job_->digest->view()),
            true};
}

void VerifyStep::cancel() {
    if (job_) job_->cancel = true;
}

// ---- ExtractStep -------------------------------------------------------------------------

struct ExtractStep::Job {
    ExtractProgress progress;
    ExtractResult result;
};

void ExtractStep::start(Task& t, PostContext& ctx) {
    job_ = std::make_shared<Job>();
    t.extract = ExtractInfo{};
    t.extract.active = true;
    t.extract.destDir = extractDestination(t.paths.final).string();
    ctx.post.submit([job = job_, archive = t.paths.final, dest = fs::path(t.extract.destDir), threads = std::min(threads_, 16),
                     id = t.req.id, gen = t.generation, &events = ctx.events](const std::stop_token& stop) {
        std::stop_callback onStop(stop, [&] { job->progress.cancel = true; });
        job->result = extractArchive(archive, dest, threads, job->progress);
        events.deliver(id, gen, [&events](Task& task) { events.stepDone(task); });
    });
}

void ExtractStep::progress(Task& t, std::chrono::steady_clock::time_point now) {
    auto& p = job_->progress;
    t.extract.done = p.done;
    t.extract.total = p.total;
    t.extract.filesDone = p.filesDone;
    t.extract.filesTotal = p.filesTotal;
    t.extract.threads = p.threads;
    t.extract.current = p.current();
    meter_.sample(t.extract.done, now);
    t.extract.speed = meter_.bytesPerSecond();
}

StepOutcome ExtractStep::finish(Task& t) {
    progress(t, std::chrono::steady_clock::now());
    t.extract.speed = 0;
    t.extract.current.clear();
    if (job_->result.ok) {
        t.extract.done = t.extract.total;
        std::error_code ec;
        if (deleteArchive_) fs::remove(t.paths.final, ec);
    } else {
        t.extract.error = job_->result.error;
    }
    return {};
}

void ExtractStep::cancel() {
    if (job_) job_->progress.cancel = true;
}

// ---- the pipeline --------------------------------------------------------------------------

std::deque<AnyPostStep> makePostSteps(const Task& t, const Settings& settings) {
    std::deque<AnyPostStep> steps;
    if (!t.req.checksum.empty()) steps.emplace_back(std::in_place_type<VerifyStep>);
    if (settings.autoExtract && isArchive(t.paths.final)) {
        int threads = settings.extractThreads > 0 ? settings.extractThreads
                                                  : static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
        steps.emplace_back(std::in_place_type<ExtractStep>, threads, settings.deleteArchiveAfterExtract);
    }
    return steps;
}

}  // namespace fdl
