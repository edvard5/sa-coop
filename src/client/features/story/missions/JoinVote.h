#pragma once
// Who plays the host's next mission. The host in a start point asks every partner who is not in it: yes brings that one
// over, no (or no answer in 30 s) leaves it out until the mission is over. The host keeps this and tells the others. No
// engine, no network: header-only for its unit test.
#include <cstdint>
#include <map>
#include <set>
#include <vector>

namespace coop {

class JoinVote {
public:
    static constexpr uint64_t kAskMs = 30000;
    // A mission's launch blinks: its flag comes up, goes down for a frame as its script takes over, and is up again, and one
    // mission may start the next the same way ("Cesar Vialpando", then its race). Over is over for this long. Taken at its
    // word, the blink let everybody in again before the first cutscene (20.12.2026).
    static constexpr uint64_t kOverMs = 2000;
    static constexpr uint64_t kLaunchMs = 30000;  // from "go" to a mission that runs; none by then: it was nothing

    enum class Phase : uint8_t { Idle, Asking, Starting, Running };
    struct Seen {
        uint8_t id;
        bool inside;  // stands in the start point: that is a yes
        bool holds;   // its game loads the host's world: the start waits for it whatever the clock says (15 s at most)
    };
    struct Verdict {
        bool start = false;
        std::vector<uint8_t> waitFor;  // who holds the start up
        std::vector<uint8_t> asked;    // of them, who has not answered
        std::vector<uint8_t> away;     // start: said yes and did not get here
    };

    Phase Now() const { return m_phase; }
    const std::set<uint8_t>& Out() const { return m_out; }
    uint32_t SecondsLeft(uint64_t now) const {
        return m_phase == Phase::Asking && now - m_since < kAskMs ? (uint32_t)((kAskMs - (now - m_since) + 999) / 1000) : 0;
    }

    // the host stands in the start point, the partners as they are in this frame
    Verdict Look(const std::vector<Seen>& partners, uint64_t now) {
        if (m_phase != Phase::Asking) {
            m_phase = Phase::Asking, m_since = now, m_skip = false;
            m_said.clear(), m_out.clear();
        }
        bool over = m_skip || now - m_since >= kAskMs;
        Verdict v;
        for (const Seen& p : partners) {
            auto it = m_said.find(p.id);
            if (it != m_said.end() && !it->second) continue;
            if (p.holds) {
                v.waitFor.push_back(p.id);
            } else if (p.inside) {
                continue;
            } else if (it != m_said.end()) {
                (over ? v.away : v.waitFor).push_back(p.id);
            } else if (over) {
                m_said[p.id] = false;
            } else {
                v.waitFor.push_back(p.id);
                v.asked.push_back(p.id);
            }
        }
        v.start = v.waitFor.empty();
        if (!v.start) return v;
        m_phase = Phase::Starting, m_since = now;
        for (auto& [id, yes] : m_said)
            if (!yes) m_out.insert(id);
        return v;
    }
    void Skip() { m_skip = true; }  // the host does not wait any more

    // True: that one is to be brought over now (it said yes, and did not before)
    bool Answer(uint8_t id, bool yes) {
        if (m_phase == Phase::Asking) {
            auto it = m_said.find(id);
            bool was = it != m_said.end() && it->second;
            m_said[id] = yes;
            return yes && !was;
        }
        return yes && m_out.erase(id) != 0;  // /join in the middle of it
    }
    void Left(uint8_t id) { m_said.erase(id), m_out.erase(id); }
    // the host walked out of the start point. True: there was something to take back
    bool Cancel() {
        if (m_phase != Phase::Asking) return false;
        Clear();
        return true;
    }
    // every frame: a story mission runs, or not. True: whoever was left out is in again
    bool Tick(bool mission, uint64_t now) {
        if (mission) {
            if (m_phase == Phase::Asking) m_said.clear();  // one that started by itself: everybody's
            m_phase = Phase::Running, m_since = now;
            return false;
        }
        bool over = m_phase == Phase::Running ? now - m_since >= kOverMs : m_phase == Phase::Starting && now - m_since >= kLaunchMs;
        if (!over) return false;
        bool had = !m_out.empty();
        Clear();
        return had;
    }
    void Clear() {
        m_phase = Phase::Idle;
        m_said.clear(), m_out.clear();
        m_skip = false;
    }

private:
    Phase m_phase = Phase::Idle;
    uint64_t m_since = 0;
    bool m_skip = false;
    std::map<uint8_t, bool> m_said;
    std::set<uint8_t> m_out;
};

}  // namespace coop
