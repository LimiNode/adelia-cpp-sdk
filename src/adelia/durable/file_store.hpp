#pragma once

#include "protocol.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

/// \file file_store.hpp
/// \brief Bounded local file-backed D1 durable adapter.
///
/// \details The adapter persists complete DurableBatch frames and reconstructs the
/// existing D1-1 conformance state after process restart.  Its v1 profile
/// covers one process and one local filesystem after a successful flush.  It
/// does not claim OS/power-loss durability, distributed consensus, workflow
/// Resume admission, provider delivery, effect execution or reconciliation.

namespace adelia::durable {

namespace detail {
struct LocalFileDurableStoreTestAccess;
}

/// \brief Recovery evidence for the physical tail of the local batch log.
enum class LocalFileTailDisposition {
    Clean, ///< Every byte belongs to a verified committed frame.
    DiscardedUncommitted, ///< A verified full body had only an absent/partial commit marker.
    Corrupt, ///< Integrity or an ambiguous boundary prevented recovery; bytes are retained.
};

/// \brief Stable spelling for local-file recovery diagnostics.
const char* to_string(LocalFileTailDisposition value) noexcept;

/// \brief Resource limits for one local append-only batch log.
struct LocalFileStoreOptions final {
    /// \brief Maximum serialized payload bytes in one batch frame; framing overhead is separate.
    std::uint64_t maximum_frame_bytes{64U * 1024U * 1024U};
    std::uint64_t maximum_log_bytes{256U * 1024U * 1024U}; ///< Maximum bytes read during one recovery pass.
    bool create_if_missing{true}; ///< Create a new log with the v1 header when the path is absent.

    bool valid() const noexcept {
        return maximum_frame_bytes != 0 &&
               maximum_log_bytes >= maximum_frame_bytes;
    }
};

/// \brief Explicit result of scanning and reconstructing one local log.
struct LocalFileRecoveryReport final {
    /// \brief D1 recovery result; Complete is required before normal operations.
    RecoveryStatus status{RecoveryStatus::Incomplete};
    /// \brief Physical tail classification, kept separate from D1 recovery status.
    LocalFileTailDisposition tail{LocalFileTailDisposition::Clean};
    std::uint64_t committed_batches{0}; ///< Number of committed batch frames replayed.
    std::uint64_t committed_records{0}; ///< Number of owner records reconstructed across all frames.
    std::string diagnostic; ///< Stable human-readable evidence for logs and conformance tests.
};

/// \brief Local append-only file adapter for the existing D1 protocol.
///
/// \details Call recover() before read/head/append.  A complete frame contains the
/// original DurableBatch, a frame digest and a final commit marker.  Recovery
/// replays complete frames through InMemoryConformanceStore, so expected-head,
/// predecessor, digest and duplicate-batch rules remain shared with D1-1.
///
/// Recovery discards a tail only after its full body/digest/batch validate and
/// only a suffix of the commit marker is missing. A partial prefix/body or
/// ambiguous v1 length fails closed as Conflict/Corrupt without changing bytes;
/// explicit host repair is required. Complete-frame corruption also leaves the
/// store unavailable. The v1 format and valid committed logs are unchanged.
/// The first successful ownership claim during recover() binds an absolute,
/// normalized physical path. Later host working-directory changes do not
/// retarget I/O. The host must serialize initial path resolution against
/// process-wide working-directory changes.
/// Parent directories must exist and resolve physically before lexical cleanup;
/// a directory-link/.. spelling preserves filesystem traversal semantics.
/// Only the final file may be created. Resolution errors refuse the claim
/// without substituting a lexical path; a later valid recovery can retry.
/// Ownership checks compare existing filesystem identities, including aliases;
/// initial creation is serialized with those checks. A missing path with
/// create_if_missing=false remains unclaimed. The host must keep owned files
/// and path bindings stable; cross-process writers and external replacement
/// are outside this local profile.
/// Adapters sharing a log namespace must use one linked implementation image
/// and ownership registry. Independently statically linked DLL/plugin copies
/// have separate registries and can acknowledge conflicting records for one
/// file; that deployment is unsupported. The host must route access through
/// one implementation owner and prevent other copies from accessing its logs.
/// Cross-image ownership is not enforced. See docs/DURABLE_EXECUTION.md.
class LocalFileDurableStore final {
public:
    /// \brief Retain path/options without file I/O; first recovery resolves and claims the path.
    explicit LocalFileDurableStore(
        std::filesystem::path path,
        LocalFileStoreOptions options = LocalFileStoreOptions{});
    ~LocalFileDurableStore();

    LocalFileDurableStore(const LocalFileDurableStore&) = delete;
    LocalFileDurableStore& operator=(const LocalFileDurableStore&) = delete;
    LocalFileDurableStore(LocalFileDurableStore&&) = delete;
    LocalFileDurableStore& operator=(LocalFileDurableStore&&) = delete;

    /// \brief Verify the log and reconstruct the committed D1 state.
    Result<LocalFileRecoveryReport> recover();

    /// \brief Read one committed stream position after successful recovery.
    /// \details A Found result owns its original confirmed batch membership,
    /// reconstructed from unchanged v1 frames. Generic D1 imposes no session
    /// pairing requirement. Read preparation may allocate; it never writes bytes.
    Result<ReadResult> read(const ReadRequest& request) const;
    /// \brief Acquire one integrity-checked stream head after recovery.
    Result<DurableStreamHead> head(const DurableStreamId& stream_id) const;
    /// \brief Validate, durably frame and publish one atomic D1 batch.
    /// \details Exceptions before memory append leave the committed projection
    /// unchanged. Any exception from memory append through acknowledgement is
    /// rethrown after making the adapter unavailable. The batch may already be
    /// on disk: recover successfully and inspect the projection before retrying.
    /// Read, head and append refuse service until that recovery succeeds.
    Result<MutationReceipt> append(const DurableBatch& batch);

    /// \brief Borrow the path; after ownership claim it is the bound absolute physical path.
    const std::filesystem::path& path() const noexcept { return m_path; }

private:
    friend struct detail::LocalFileDurableStoreTestAccess;

    enum class FaultInjectionPoint {
        None,
        BeforeFrameWrite,
        AfterFrameBodyBeforeCommit,
        AfterCommitBeforeAcknowledgement,
        ExceptionAfterMemoryPublication,
        ExceptionAfterFrameBodyBeforeCommit,
        ExceptionAfterCommitBeforeAcknowledgement,
        AllocationAfterMemoryPublication,
    };

    Result<LocalFileRecoveryReport> recover_unlocked();
    Result<void> ensure_ready_unlocked() const;
    Result<void> claim_path_unlocked();
    void release_path_unlocked() noexcept;

    std::filesystem::path m_path;
    LocalFileStoreOptions m_options;
    mutable std::mutex m_mutex;
    std::unique_ptr<InMemoryConformanceStore> m_store;
    bool m_ready{false};
    bool m_path_claimed{false};
    std::string m_path_key;
    FaultInjectionPoint m_next_fault{FaultInjectionPoint::None};
};

}  // namespace adelia::durable
