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
#include <memory>
#include <mutex>
#include <optional>
#include <string>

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

    class MxlOutputs final : public engine::Outputs
    {
    public:
        /// Creates the flows and their writers in `domain` (the directory `dir`). Throws on failure.
        MxlOutputs(mxlio::Domain& domain, std::string dir, mxlio::VideoFlowParams video, std::optional<mxlio::VideoFlowParams> key,
            std::optional<mxlio::AudioFlowParams> audio)
            : _domain(domain)
            , _dir(std::move(dir))
            // Samples per commit: one grain period, rounded up (1080p50: 960, 59.94: 801).
            , _audioBatch(static_cast<int>((48000 * video.rateDenominator + video.rateNumerator - 1) / video.rateNumerator))
            , _video{std::move(video), nullptr, 0, -1}
            , _key{std::move(key), nullptr, 0, -1}
            , _audio{std::move(audio), nullptr, 0, -1}
        {
            recreateMissing();
        }

        ~MxlOutputs() override
        {
            release(_video, std::move(_video.writer));
            release(_key, std::move(_key.writer));
            release(_audio, std::move(_audio.writer));
        }

        MxlOutputs(MxlOutputs const&) = delete;
        MxlOutputs& operator=(MxlOutputs const&) = delete;

        void writeVideo(std::uint64_t index, engine::GrainBuffers const& frame) override
        {
            std::unique_lock const lock{_mutex, std::try_to_lock};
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
            std::unique_lock const lock{_mutex, std::try_to_lock};
            if (lock && _key.writer)
            {
                failed(_key.writer->writeFrame(index, frame.key.data(), frame.key.size()), "key");
            }
        }

        void writeAudio(std::uint64_t endSample, float const* interleaved, std::size_t frames) override
        {
            std::unique_lock const lock{_mutex, std::try_to_lock};
            if (lock && _audio.writer)
            {
                failed(_audio.writer->write(endSample, interleaved, frames), "audio");
            }
        }

        [[nodiscard]] std::uint64_t failures() const { return _failures.load(); }

        /// True when a flow this process writes is no longer in the domain directory (removed or
        /// replaced from outside): the writer still writes, into memory no reader can open.
        [[nodiscard]] bool missing() const { return missing(_video) || missing(_key) || missing(_audio); }

        /// Creates the missing flows again, under the same ids; the others are not touched. Returns
        /// how many. Throws on failure (the next call tries again). One thread only.
        int recreateMissing() { return recreate(_video, 1) + recreate(_key, 1) + recreate(_audio, _audioBatch); }

    private:
        template<typename Params, typename Writer>
        struct Output
        {
            std::optional<Params> params; // empty: this output is off
            std::unique_ptr<Writer> writer;
            ino_t inode = 0; // of the flow's data file; 0: no flow
            int file = -1;   // that data file, only to lock it in release()
        };

        [[nodiscard]] std::string dataFile(util::Uuid const& id) const { return _dir + "/" + id.toString() + ".mxl-flow/data"; }

        [[nodiscard]] ino_t inodeOf(util::Uuid const& id) const
        {
            struct stat st{};
            return ::stat(dataFile(id).c_str(), &st) == 0 ? st.st_ino : 0;
        }

        template<typename Params, typename Writer>
        [[nodiscard]] bool missing(Output<Params, Writer> const& output) const
        {
            return output.params && (output.inode == 0 || inodeOf(output.params->id) != output.inode);
        }

        /// Closes a writer. MXL then deletes the flow by its path when no one else locks the writer's
        /// own data file. When that path no longer has our file, a flow there belongs to another
        /// writer (a second instance with the same ids): a lock of our own keeps MXL from deleting it.
        template<typename Params, typename Writer>
        void release(Output<Params, Writer>& output, std::unique_ptr<Writer> writer)
        {
            if (output.file >= 0 && missing(output))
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
        }

        template<typename Params, typename Writer>
        int recreate(Output<Params, Writer>& output, int commitBatchHint)
        {
            if (!missing(output))
            {
                return 0;
            }
            // The mutex only covers the pointer moves: the tick thread never waits for a flow.
            std::unique_ptr<Writer> writer;
            {
                std::lock_guard const lock{_mutex};
                writer = std::move(output.writer);
            }
            release(output, std::move(writer)); // first: MXL gives a second writer of the same flow id the old memory
            writer = std::make_unique<Writer>(_domain, *output.params, commitBatchHint);
            output.file = ::open(dataFile(output.params->id).c_str(), O_RDONLY | O_CLOEXEC);
            struct stat st{};
            output.inode = ::fstat(output.file, &st) == 0 ? st.st_ino : 0;
            std::lock_guard const lock{_mutex};
            output.writer = std::move(writer);
            return 1;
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
        std::mutex _mutex; // the writer pointers
        Output<mxlio::VideoFlowParams, mxlio::VideoWriter> _video;
        Output<mxlio::VideoFlowParams, mxlio::VideoWriter> _key;
        Output<mxlio::AudioFlowParams, mxlio::AudioWriter> _audio;
        std::atomic<std::uint64_t> _failures{0};
    };
}
