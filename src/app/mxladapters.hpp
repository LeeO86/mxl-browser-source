// SPDX-License-Identifier: MIT
// The engine's clock and outputs over libmxl: TAI from MXL's time functions, grains and
// samples through the flow writers.
#pragma once

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include <mxl/time.h>

#include "engine/engine.hpp"
#include "mxlio/audiowriter.hpp"
#include "mxlio/videowriter.hpp"
#include "util/logging.hpp"

namespace mbs::app
{
    class MxlClock final : public engine::Clock
    {
    public:
        MxlClock(std::int64_t rateNum, std::int64_t rateDen)
            : _rate{rateNum, rateDen}
        {
        }

        [[nodiscard]] std::uint64_t nowNs() const override { return mxlGetTime(); }
        [[nodiscard]] std::uint64_t indexAt(std::uint64_t taiNs) const override { return mxlTimestampToIndex(&_rate, taiNs); }
        [[nodiscard]] std::uint64_t indexNs(std::uint64_t index) const override { return mxlIndexToTimestamp(&_rate, index); }

        /// 48 kHz sample index at the start of grain `index`: index·48000·den/num, exact.
        [[nodiscard]] std::uint64_t sampleAt(std::uint64_t index) const override
        {
            __extension__ using U128 = unsigned __int128;
            return static_cast<std::uint64_t>(U128{index} * 48000U * static_cast<std::uint64_t>(_rate.denominator) / static_cast<std::uint64_t>(_rate.numerator));
        }

        /// TAI − CLOCK_MONOTONIC, from a monotonic reading on each side of the TAI one. Of three
        /// tries the tightest pair wins: a preemption between the reads skews one try by up to half
        /// its length, and would read as frame clock drift.
        [[nodiscard]] std::int64_t monotonicOffsetNs() const override
        {
            auto const mono = [] {
                timespec ts{};
                clock_gettime(CLOCK_MONOTONIC, &ts);
                return static_cast<std::int64_t>(ts.tv_sec) * 1'000'000'000LL + ts.tv_nsec;
            };
            std::int64_t best = 0;
            std::int64_t bestWidth = -1;
            for (int i = 0; i < 3; ++i)
            {
                auto const before = mono();
                auto const tai = static_cast<std::int64_t>(mxlGetTime());
                auto const after = mono();
                if (bestWidth < 0 || after - before < bestWidth)
                {
                    bestWidth = after - before;
                    best = tai - (before + (after - before) / 2);
                }
            }
            return best;
        }

        void sleepUntil(std::uint64_t taiNs) override
        {
            timespec ts{};
            ts.tv_sec = static_cast<time_t>(taiNs / 1'000'000'000ULL);
            ts.tv_nsec = static_cast<long>(taiNs % 1'000'000'000ULL);
            while (clock_nanosleep(CLOCK_TAI, TIMER_ABSTIME, &ts, nullptr) == EINTR)
            {
            }
        }

    private:
        mxlRational _rate;
    };

    /// Which outputs are on (IS-05 master_enable of their senders).
    struct OutputsOn
    {
        bool video = true;
        bool key = true;
        bool audio = true;
    };

    class MxlOutputs final : public engine::Outputs
    {
    public:
        /// Creates the flows that are `on` and their writers in `domain` (the directory `dir`). Throws on failure.
        MxlOutputs(mxlio::Domain& domain, std::string dir, mxlio::VideoFlowParams video, std::optional<mxlio::VideoFlowParams> key,
            std::optional<mxlio::AudioFlowParams> audio, OutputsOn on)
            : _domain(domain)
            , _dir(std::move(dir))
            // Samples per commit: one grain period, rounded up (1080p50: 960, 59.94: 801).
            , _audioBatch(static_cast<int>((48000 * video.rateDenominator + video.rateNumerator - 1) / video.rateNumerator))
        {
            _video.params = std::move(video);
            _key.params = std::move(key);
            _audio.params = std::move(audio);
            createMissing(on);
        }

        ~MxlOutputs() override
        {
            close(_video);
            close(_key);
            close(_audio);
        }

        MxlOutputs(MxlOutputs const&) = delete;
        MxlOutputs& operator=(MxlOutputs const&) = delete;

        void writeVideo(std::uint64_t index, engine::GrainBuffers const& frame) override
        {
            std::unique_lock const lock{_video.mutex, std::try_to_lock};
            if (lock && _video.writer)
            {
                auto const status = frame.alpha.empty()
                                        ? _video.writer->writeFrame(index, frame.fill.data(), frame.fill.size())
                                        : _video.writer->writeFrameWithKey(index, frame.fill.data(), frame.fill.size(), frame.alpha.data(), frame.alpha.size());
                failed(status, "video");
            }
        }

        void writeKey(std::uint64_t index, engine::GrainBuffers const& frame) override
        {
            std::unique_lock const lock{_key.mutex, std::try_to_lock};
            if (lock && _key.writer)
            {
                failed(_key.writer->writeFrame(index, frame.key.data(), frame.key.size()), "key");
            }
        }

        void writeAudio(std::uint64_t endSample, float const* interleaved, std::size_t frames) override
        {
            std::unique_lock const lock{_audio.mutex, std::try_to_lock};
            if (lock && _audio.writer)
            {
                failed(_audio.writer->write(endSample, interleaved, frames), "audio");
            }
        }

        [[nodiscard]] std::uint64_t failures() const { return _failures.load(); }

        /// True when a flow that is on is no longer in the domain directory (removed or replaced from
        /// outside): the writer still writes, into memory no reader can open.
        [[nodiscard]] bool lost(OutputsOn on) const { return (on.video && lost(_video)) || (on.key && lost(_key)) || (on.audio && lost(_audio)); }

        /// True when a flow that is on has to be created (switched on, lost, or not possible before).
        [[nodiscard]] bool missing(OutputsOn on) const { return (on.video && missing(_video)) || (on.key && missing(_key)) || (on.audio && missing(_audio)); }

        // removeOff() and createMissing(): on one thread only, and never on the tick thread, a large
        // flow takes several frames.

        /// Removes the flows that are off.
        void removeOff(OutputsOn on)
        {
            on.video ? void() : close(_video);
            on.key ? void() : close(_key);
            on.audio ? void() : close(_audio);
        }

        /// Creates the missing flows that are on, under the same ids; the others are not touched.
        /// Tries every flow, then throws the first failure (the next call tries again).
        void createMissing(OutputsOn on)
        {
            std::exception_ptr failure;
            create(_video, on.video, 1, failure);
            create(_key, on.key, 1, failure);
            create(_audio, on.audio, _audioBatch, failure);
            if (failure)
            {
                std::rethrow_exception(failure);
            }
        }

        /// Flows created again after they were lost, since the last call.
        int takeRecreated() { return std::exchange(_recreated, 0); }

    private:
        template<typename Params, typename Writer>
        struct Output
        {
            std::optional<Params> params; // empty: this configuration has no such output
            std::mutex mutex;             // the writer pointer; one per flow, so switching one never costs another a grain
            std::unique_ptr<Writer> writer;
            ino_t inode = 0;     // of the flow's data file; 0: no flow
            int file = -1;       // that data file, only to lock it in close()
            bool again = false;  // it was lost and is not back yet
        };

        [[nodiscard]] std::string dataFile(util::Uuid const& id) const { return _dir + "/" + id.toString() + ".mxl-flow/data"; }

        [[nodiscard]] ino_t inodeOf(util::Uuid const& id) const
        {
            struct stat st{};
            return ::stat(dataFile(id).c_str(), &st) == 0 ? st.st_ino : 0;
        }

        template<typename Params, typename Writer>
        [[nodiscard]] bool lost(Output<Params, Writer> const& output) const
        {
            return output.inode != 0 && inodeOf(output.params->id) != output.inode;
        }

        template<typename Params, typename Writer>
        [[nodiscard]] bool missing(Output<Params, Writer> const& output) const
        {
            return output.params && (output.inode == 0 || lost(output));
        }

        /// Closes a writer. MXL then deletes the flow by its path when no one else locks the writer's
        /// own data file. When that path no longer has our file, a flow there belongs to another
        /// writer (a second instance with the same ids): a lock of our own keeps MXL from deleting it.
        template<typename Params, typename Writer>
        void close(Output<Params, Writer>& output)
        {
            // The mutex only covers the pointer moves: the tick thread never waits for a flow.
            std::unique_ptr<Writer> writer;
            {
                std::lock_guard const lock{output.mutex};
                writer = std::move(output.writer);
            }
            if (output.file >= 0 && lost(output))
            {
                ::flock(output.file, LOCK_SH | LOCK_NB);
            }
            writer.reset();
            if (output.file >= 0)
            {
                ::close(output.file);
            }
            output.file = -1;
            output.inode = 0;
            output.again = false;
        }

        template<typename Params, typename Writer>
        void create(Output<Params, Writer>& output, bool on, int commitBatchHint, std::exception_ptr& failure)
        {
            if (!on || !missing(output))
            {
                return;
            }
            bool const again = output.again || output.inode != 0;
            close(output); // first: MXL gives a second writer of the same flow id the old memory
            output.again = again;
            try
            {
                auto writer = std::make_unique<Writer>(_domain, *output.params, commitBatchHint);
                output.file = ::open(dataFile(output.params->id).c_str(), O_RDONLY | O_CLOEXEC);
                struct stat st{};
                output.inode = ::fstat(output.file, &st) == 0 ? st.st_ino : 0;
                _recreated += std::exchange(output.again, false) ? 1 : 0;
                std::lock_guard const lock{output.mutex};
                output.writer = std::move(writer);
            }
            catch (...)
            {
                failure = failure ? failure : std::current_exception();
            }
        }

        void failed(mxlStatus status, char const* flow)
        {
            if (status == MXL_STATUS_OK)
            {
                return;
            }
            // Logged at the first failure and then every 500th, not per grain.
            if (_failures.fetch_add(1) % 500 == 0)
            {
                log::error("mxl_write_failed", {{"flow", flow}, {"status", static_cast<int>(status)}});
            }
        }

        mxlio::Domain& _domain;
        std::string _dir;
        int _audioBatch;
        int _recreated = 0;
        Output<mxlio::VideoFlowParams, mxlio::VideoWriter> _video;
        Output<mxlio::VideoFlowParams, mxlio::VideoWriter> _key;
        Output<mxlio::AudioFlowParams, mxlio::AudioWriter> _audio;
        std::atomic<std::uint64_t> _failures{0};
    };
}
