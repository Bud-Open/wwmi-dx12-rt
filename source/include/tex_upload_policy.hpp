#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace wwmi::tex_upload_policy {

enum class UploadLane : uint8_t {
    InlineSync = 0,
    DetachedWorldTexture = 1,
};

enum class UploadTicketState : uint8_t {
    NotTracked = 0,
    Queued = 1,
    InFlight = 2,
    Completed = 3,
    Failed = 4,
};

constexpr UploadLane ClassifyUploadLane(bool is_texture, bool is_fresh_create, bool detached_scope,
    bool has_active_cl) noexcept
{
    if (is_texture && is_fresh_create && (detached_scope || !has_active_cl))
        return UploadLane::DetachedWorldTexture;
    return UploadLane::InlineSync;
}

constexpr bool ShouldUseUploadRing(UploadLane lane) noexcept
{
    return lane == UploadLane::InlineSync;
}

constexpr bool ShouldDrainUploadOnList(UploadLane lane, bool list_allows_detached) noexcept
{
    if (lane == UploadLane::DetachedWorldTexture)
        return list_allows_detached;
    return true;
}

constexpr bool IsTicketUnready(UploadTicketState state) noexcept
{
    return state == UploadTicketState::Queued ||
        state == UploadTicketState::InFlight ||
        state == UploadTicketState::Failed;
}

constexpr bool IsTicketPendingGpu(UploadTicketState state) noexcept
{
    return state == UploadTicketState::Queued || state == UploadTicketState::InFlight;
}

constexpr bool CanPublishDeferredTexture(unsigned job_gen, unsigned current_gen, bool catalog_loaded,
    UploadTicketState ticket_state) noexcept
{
    if (!catalog_loaded || job_gen != current_gen)
        return false;
    return ticket_state == UploadTicketState::NotTracked ||
        ticket_state == UploadTicketState::Completed;
}

constexpr bool ShouldDrainDetachedOnEngineFrame(bool bind_back_buffer, bool frame_end_armed,
    uint64_t game_submit_queue, uint64_t submit_queue) noexcept
{
    if (!bind_back_buffer)
        return true;
    if (frame_end_armed)
        return false;
    return game_submit_queue == 0 || game_submit_queue == submit_queue;
}

// Direct GameQueue drain during ExecuteCommandLists: prevents detached texture
// starvation whenever Present runs on a separate queue (e.g. Streamline/DLSS-G
// menus where FG pauses so FrameEndStep is disarmed, or 250ms Present fallback)
// while never touching PresentQueue or acquiring cross-queue waits.
constexpr bool ShouldDrainDetachedOnGameExecute(bool has_queued_detached, bool is_direct_queue,
    uint64_t game_submit_queue, uint64_t exec_queue,
    uint32_t game_submit_tid, uint32_t exec_tid) noexcept
{
    if (!has_queued_detached || !is_direct_queue)
        return false;
    if (game_submit_queue == 0 || exec_queue != game_submit_queue)
        return false;
    return game_submit_tid != 0 && exec_tid == game_submit_tid;
}

class DetachedTicketTable {
public:
    void MarkQueued(const void* res)
    {
        if (!res) return;
        SetState(res, UploadTicketState::Queued);
    }

    void MarkInFlight(const void* res)
    {
        if (!res) return;
        auto it = states_.find(res);
        if (it == states_.end()) return;
        SetExisting(it, UploadTicketState::InFlight);
    }

    bool MarkCompleted(const void* res)
    {
        if (!res) return false;
        auto it = states_.find(res);
        if (it == states_.end()) return false;
        const bool was_unready = IsTicketUnready(it->second);
        SetExisting(it, UploadTicketState::Completed);
        return was_unready;
    }

    void MarkFailed(const void* res)
    {
        if (!res) return;
        auto it = states_.find(res);
        if (it == states_.end()) return;
        SetExisting(it, UploadTicketState::Failed);
    }

    UploadTicketState Query(const void* res) const noexcept
    {
        if (!res) return UploadTicketState::NotTracked;
        const auto it = states_.find(res);
        return it == states_.end() ? UploadTicketState::NotTracked : it->second;
    }

    bool IsUnready(const void* res) const noexcept
    {
        return IsTicketUnready(Query(res));
    }

    bool Erase(const void* res)
    {
        if (!res) return false;
        auto it = states_.find(res);
        if (it == states_.end()) return false;
        if (IsTicketUnready(it->second) && unready_count_ > 0)
            --unready_count_;
        states_.erase(it);
        return true;
    }

    void Clear()
    {
        states_.clear();
        unready_count_ = 0;
    }

    size_t Size() const noexcept { return states_.size(); }
    size_t UnreadyCount() const noexcept { return unready_count_; }

private:
    using Map = std::unordered_map<const void*, UploadTicketState>;

    void SetExisting(Map::iterator it, UploadTicketState next) noexcept
    {
        const bool was = IsTicketUnready(it->second);
        const bool now = IsTicketUnready(next);
        if (was && !now && unready_count_ > 0)
            --unready_count_;
        else if (!was && now)
            ++unready_count_;
        it->second = next;
    }

    void SetState(const void* res, UploadTicketState next)
    {
        auto it = states_.find(res);
        if (it != states_.end()) {
            SetExisting(it, next);
            return;
        }
        states_.emplace(res, next);
        if (IsTicketUnready(next))
            ++unready_count_;
    }

    Map    states_;
    size_t unready_count_ = 0;
};

} // namespace wwmi::tex_upload_policy
