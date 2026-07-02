/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license
 */

#ifndef _MOD_BG_AUTO_QUEUE_H_
#define _MOD_BG_AUTO_QUEUE_H_

#include "DBCEnums.h"
#include "ObjectGuid.h"
#include "Optional.h"
#include "SharedDefines.h"

#include <array>
#include <string>
#include <vector>

class Battleground;
class Player;

// PlayerSettings layout for this module. source = "mod-bg-auto-queue".
enum BgAutoQueueSetting
{
    BG_AUTO_QUEUE_SETTING_OPT_OUT = 0 // value: 0 = opted in (default), 1 = opted out
};

class BgAutoQueue
{
public:
    static BgAutoQueue* instance();

    void LoadConfig();

    bool IsEnabled() const { return _enabled; }

    // Opt-out is stored as a per-character core PlayerSetting; these are thin
    // wrappers over Player::GetPlayerSetting/UpdatePlayerSetting.
    bool IsOptedOut(Player* player) const;
    void SetOptOut(Player* player, bool optedOut);

    bool IsLevelEligible(uint8 level) const;

    // Why an online player was not queued during a pass. Reported by
    // .bgevents run so an operator can tell exactly which filter fired
    // (e.g. an opted-out character looks identical to a wrong-level one
    // from the outside).
    enum class SkipReason : uint8
    {
        NotInWorld = 0,
        OptedOut,
        Level,
        Dungeon,
        InBattleground,
        AlreadyQueued,
        Deserter,
        Lfg,
        DeathKnightEbonHold,
        GameMaster,
        Aura,               // carries one of the configured skip auras
        Afk,                // flagged AFK
        NoBracket,          // no PvP bracket for the level on the reference map
        Count
    };

    static char const* GetSkipReasonLabel(SkipReason reason);

    // Outcome of a queue pass, reported back to .bgevents run so an operator
    // can see whether anyone was actually queued, broken down per bracket,
    // plus why the rest were skipped.
    struct QueuePassResult
    {
        struct BracketCount
        {
            uint32 minLevel = 0;
            uint32 maxLevel = 0;
            uint32 players = 0;
        };

        uint32 players = 0;                 // total players queued across all brackets
        std::vector<BracketCount> brackets; // one entry per bracket that queued >= 1 player, sorted by level

        uint32 considered = 0;              // online players examined this pass
        std::array<uint32, static_cast<size_t>(SkipReason::Count)> skipped{}; // per-reason skip tally
        uint32 bracketsWithoutBg = 0;       // populated brackets with no eligible BG to queue into
        uint32 skippedAtQueueTime = 0;      // eligible players dropped by re-check/veto at queue time
    };

    // Runs a single per-bracket queue pass. Does NOT check _enabled — it is
    // invoked both by the periodic Update (enabled path) and by .bgevents run
    // (always), so the Enable/Interval gate lives only in Update.
    QueuePassResult RunQueuePass();

    // Drives the periodic queue pass. Call from WorldScript::OnUpdate.
    void Update(uint32 diff);

    // Milliseconds until the next automatic pass (0 when no pass is scheduled).
    uint32 GetTimeUntilNextPass() const;

private:
    BgAutoQueue() = default;

    // Per-bracket bucket of eligible players gathered during a pass. Players
    // are stored by GUID and re-resolved at queue time (never store a
    // long-lived Player*).
    struct BracketBucket
    {
        std::vector<ObjectGuid> players;
        uint32 alliance = 0;
        uint32 horde = 0;
        uint32 minLevel = 0; // bracket level range, drives waiter counting and logging
        uint32 maxLevel = 0;
    };

    // Shared per-player eligibility used by both the queue pass and the
    // warning broadcast. Excludes the BG-specific OnPlayerCanJoinInBattleground
    // Queue veto (that runs only at queue time). When non-null, reason is set
    // to the first failing filter (only meaningful when this returns false).
    bool IsEligible(Player* player, SkipReason* reason = nullptr) const;

    // True when the player can be queued into bgTypeId at their level.
    bool CanEnter(Player* player, BattlegroundTypeId bgTypeId) const;

    // True when at least one bucket player can be queued into bgTypeId at their
    // level (subset-friendly; QueueBucket skips the rest at queue time).
    bool BucketHasAnyFit(BattlegroundTypeId bgTypeId, BracketBucket const& bucket) const;

    // True when at least one bucket player resolves, on this live game's own map,
    // to this game's own bracket and has BG access for its type.
    bool BucketFitsLiveBg(Battleground* bg, BracketBucket const& bucket) const;

    struct QueuedWaiters
    {
        uint32 total = 0;
        uint32 alliance = 0;
        uint32 horde = 0;
    };

    // Counts uninvited players already sitting in bgTypeId's core queue, in the
    // candidate BG's own map-relative bracket(s) spanning [minLevel, maxLevel]
    // (bracket indices are numbered per map), split by the players' real faction
    // (RealTeamID, immune to CFBG's staging mutations of teamId). Scans every
    // solo/premade/cross-faction group bucket because which bucket a manual
    // queuer lands in depends on whether mod-cfbg is active. Groups already
    // invited to a forming instance are skipped.
    QueuedWaiters CountUninvitedWaiters(BattlegroundTypeId bgTypeId,
        uint32 minLevel, uint32 maxLevel) const;

    // Bracket-aware MinPlayersPerTeam for viability math: resolves the bucket's
    // bracket on the candidate BG's own map and returns the same override-aware
    // minimum core matching uses (GetMinPlayersPerTeam, BattlegroundUtils.h), so
    // Battleground.Override.LowLevels.MinPlayers is honoured on sub-max brackets.
    // Bucket levels come from the WSG reference map, so the candidate may have no
    // bracket at minLevel (hence the maxLevel retry) or none at all, in which
    // case the raw template minimum is returned.
    uint32 GetEffectiveMinPlayersPerTeam(Battleground* bgTemplate, BracketBucket const& bucket) const;

    // Viability per CrossFaction: cross-faction => total >= 2*min; otherwise
    // each faction tally >= min. Includes uninvited players already queued for
    // the candidate BG at the bucket's levels, not just the freshly-gathered batch.
    bool IsViable(Battleground* bgTemplate, BracketBucket const& bucket) const;

    // Selects the BG for a populated bracket: live-BG reinforcement first,
    // then a not-yet-running BG that already has uninvited queuers, then a
    // random pick from the configured pool with documented fallbacks. On a
    // live-BG pick, liveBracket carries the matched game's own map-relative
    // bracket id; it stays empty on every other path.
    BattlegroundTypeId SelectBattlegroundForBracket(BracketBucket const& bucket,
        Optional<BattlegroundBracketId>& liveBracket) const;

    // Queues every player in the bucket into bgTypeId, then schedules one
    // queue update per distinct bracket queued into. When liveBracket is set
    // (live-BG reinforcement), players whose own bracket differs are skipped —
    // that game's queue list would never serve them. Under strict CFBG
    // EvenTeams (see _evenTeamsStrict), an odd wave (re-validated players plus
    // uninvited waiters) leaves its newest player unqueued for this pass so no
    // solo is stranded behind an allowedDiff of 0; the next pass picks them up.
    // Returns the number of players queued. When non-null, skippedAtQueueTime
    // is incremented for each bucket player dropped by the queue-time re-check,
    // the BG-specific veto, or the off-bracket skip (not for the parity trim —
    // a deferral, not a drop).
    uint32 QueueBucket(BattlegroundTypeId bgTypeId, BracketBucket const& bucket,
        Optional<BattlegroundBracketId> liveBracket, uint32* skippedAtQueueTime = nullptr);

    void BroadcastWarning() const;

    // Rebuilds _pool from the configured _poolRaw against the battleground
    // templates that exist right now. Called at the start of every pass so a
    // pass always reflects the current templates (templates are not yet loaded
    // at config-load time, and may change on .reload). Cheap: _poolRaw is tiny.
    void ResolvePool();

    bool _enabled = true;
    uint32 _levelMin = 10;
    uint32 _levelMax = 79;
    std::vector<BattlegroundTypeId> _poolRaw; // type ids parsed from config, unvalidated
    std::vector<BattlegroundTypeId> _pool;    // _poolRaw filtered to usable templates
    uint32 _intervalMs = 45u * 60u * 1000u;
    uint32 _initialDelayMs = 0;
    uint32 _warningLeadMs = 60u * 1000u;
    bool _crossFaction = true;
    bool _evenTeamsStrict = false; // mod-cfbg EvenTeams with threshold 0 (see LoadConfig)
    bool _skipGameMasters = true;
    bool _skipAfk = true;
    std::vector<uint32> _skipAuras; // aura ids that exclude a player from a pass
    std::string _broadcastMessage;

    uint32 _elapsedMs = 0;
    bool _warningSent = false;
    bool _firstPass = true;
    // Latches the CrossFaction/matcher WARN to once per config load (mutable:
    // CountUninvitedWaiters is const).
    mutable bool _matcherWarnLogged = false;
};

#define sBgAutoQueue BgAutoQueue::instance()

#endif // _MOD_BG_AUTO_QUEUE_H_
