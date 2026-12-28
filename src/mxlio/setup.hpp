// SPDX-License-Identifier: MIT
// Output domain preparation (SPEC §9): tmpfs check, domain files written once,
// an existing different id kept. No libmxl here, so unit tests can use it.
#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace mbs::mxlio
{
    /// The MXL root is missing, or neither it nor the domain directory is on a tmpfs (exit 78).
    class RootError : public std::runtime_error
    {
    public:
        using std::runtime_error::runtime_error;
    };

    [[nodiscard]] bool isTmpfs(std::string const& path);

    struct DomainSetup
    {
        std::string id;      // the id the domain really has
        bool created = false;
        bool mismatch = false; // an existing domain_def.json had another id (kept)
    };

    /// Checks the root or `dir` is a tmpfs (when requireTmpfs), creates `dir` with domain_def.json and options.json
    /// when missing, never rewrites them. Adds nothing to a directory with another id (mismatch). Throws RootError, or std::runtime_error on I/O errors.
    DomainSetup prepareDomain(std::string const& root, std::string const& dir, std::string const& wantedId, std::string const& label,
        std::uint64_t historyNs, bool requireTmpfs);

    /// Removes the own domain directory; refuses the root, mirror domains, a directory whose
    /// domain_def.json does not have `ownId`, one with another domain inside, and one
    /// another process still writes in (close the own writers first). Returns false when refused.
    bool removeDomain(std::string const& root, std::string const& dir, std::string const& ownId);

    /// Raises RLIMIT_NOFILE to its hard limit (MXL keeps one descriptor per grain).
    void raiseFileLimit();

    /// The directory under `shmRoot` (/dev/shm) for Chromium's histogram file of this instance
    /// (SPEC §6): per NMOS seed and uid, so instances that share /dev/shm keep their own.
    [[nodiscard]] std::string metricsShmDir(std::string const& shmRoot, std::string const& seed, unsigned uid);

    /// Makes `link` a symbolic link to `target`, a fresh empty directory of this user. False with
    /// `error` naming the step that failed (a `target` of another user is never removed).
    bool linkToFreshDir(std::string const& link, std::string const& target, std::string& error);

    /// Removes the service-worker registrations of a Chromium profile (`<profile>/Default/Service
    /// Worker/Database` and `ScriptCache`), keeping the Cache Storage pages use without workers
    /// (SPEC §14.3). The parts removed, empty when there were none.
    std::vector<std::string> removeServiceWorkerRegistrations(std::string const& profile);
}
