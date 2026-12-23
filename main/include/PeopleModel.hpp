#pragma once
/**
 * @file PeopleModel.hpp
 * @brief Hardware independent data model: people who own credentials (fingers, NFC tags, Home Key).
 *
 * No ESP-IDF includes, so it can be unit-tested on a host (test_host/people_test.cpp).
 * Persistence format is a small line based text format (see serialize()/parse()).
 */
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

namespace people {

enum class CredType : uint8_t { Finger = 0, Tag = 1, HomeKey = 2 };

struct Credential {
  CredType type = CredType::Finger;
  std::string id;      // Finger: decimal sensor slot. Tag: upper-case hex UID. HomeKey: upper-case hex endpoint id.
  std::string label;   // e.g. "rechter Zeigefinger"
  bool canUnlock = true;
};

struct Person {
  uint16_t pid = 0;
  std::string name;
  bool enabled = true;   // false = none of this person's fingers/tags unlock
  std::vector<Credential> creds;
};

enum class Access { Unknown, Allowed, Blocked };

class Model {
public:
  static constexpr size_t MAX_PEOPLE = 32;
  static constexpr size_t MAX_CREDS_PER_PERSON = 12;
  static constexpr size_t MAX_NAME_BYTES = 31;
  static constexpr size_t MAX_UNASSIGNED = 200;   // everything the sensor can hold
  /** Reserved, always blocked person that collects fingers nobody owns. */
  static constexpr const char* UNASSIGNED = "Nicht zugeordnet";

  const std::vector<Person>& all() const { return people_; }

  const Person* find(uint16_t pid) const {
    for (const auto& p : people_) if (p.pid == pid) return &p;
    return nullptr;
  }

  /** Finds the owner of a credential. */
  const Person* findByCredential(CredType type, const std::string& id, const Credential** out = nullptr) const {
    for (const auto& p : people_)
      for (const auto& c : p.creds)
        if (c.type == type && c.id == id) { if (out) *out = &c; return &p; }
    return nullptr;
  }

  /** Decision for a credential: Unknown (not assigned to anybody), Allowed or Blocked. */
  Access decide(CredType type, const std::string& id) const {
    const Credential* c = nullptr;
    const Person* p = findByCredential(type, id, &c);
    if (!p) return Access::Unknown;
    return (p->enabled && c->canUnlock) ? Access::Allowed : Access::Blocked;
  }

  /** Returns the reserved person, creating it if needed. 0 when there is no room for it. */
  uint16_t unassigned() {
    for (auto& p : people_) if (p.name == UNASSIGNED) { p.enabled = false; return p.pid; }
    if (people_.size() >= MAX_PEOPLE + 1) return 0;
    Person p;
    p.pid = nextPid_();
    p.name = UNASSIGNED;
    p.enabled = false;
    people_.push_back(p);
    return p.pid;
  }

  /** True if any finger belongs to a real person (not to the reserved one). */
  bool hasAssignedFingers() const {
    for (const auto& p : people_)
      if (p.name != UNASSIGNED)
        for (const auto& c : p.creds) if (c.type == CredType::Finger) return true;
    return false;
  }

  bool hasRoom(uint16_t pid) const {
    const Person* p = find(pid);
    return p && p->creds.size() < maxCreds_(*p);
  }

  /** A finger was just stored in this slot: whoever owned the slot before must not pass on their rights. */
  std::string assignNewFinger(uint16_t pid, uint16_t slot, const std::string& label) {
    const std::string id = std::to_string(slot);
    removeCredential(CredType::Finger, id);
    if (!hasRoom(pid)) pid = unassigned();
    return addCredential(pid, CredType::Finger, id, label, true);
  }

  // All mutators return an empty string on success, otherwise a (German) error message.
  std::string addPerson(const std::string& rawName, uint16_t* pidOut = nullptr) {
    std::string name;
    if (auto e = cleanName(rawName, name); !e.empty()) return e;
    if (name == UNASSIGNED) return "Dieser Name ist reserviert";
    if (nameTaken_(name, 0)) return "Diesen Namen gibt es schon";
    if (people_.size() >= MAX_PEOPLE) return "Zu viele Personen";
    Person p;
    p.pid = nextPid_();
    p.name = name;
    people_.push_back(p);
    if (pidOut) *pidOut = p.pid;
    return "";
  }

  std::string renamePerson(uint16_t pid, const std::string& rawName) {
    Person* p = mut_(pid);
    if (!p) return "Person nicht gefunden";
    std::string name;
    if (auto e = cleanName(rawName, name); !e.empty()) return e;
    if (name == UNASSIGNED || p->name == UNASSIGNED) return "Dieser Name ist reserviert";
    if (nameTaken_(name, pid)) return "Diesen Namen gibt es schon";
    p->name = name;
    return "";
  }

  std::string setEnabled(uint16_t pid, bool enabled) {
    Person* p = mut_(pid);
    if (!p) return "Person nicht gefunden";
    if (enabled && p->name == UNASSIGNED) return "Bitte die Eintraege einer Person zuordnen";
    p->enabled = enabled;
    return "";
  }

  /** Removes the person; `removed` receives its credentials so the caller can wipe them from the hardware. */
  std::string removePerson(uint16_t pid, std::vector<Credential>* removed = nullptr) {
    auto it = std::find_if(people_.begin(), people_.end(), [&](const Person& p) { return p.pid == pid; });
    if (it == people_.end()) return "Person nicht gefunden";
    if (removed) *removed = it->creds;
    people_.erase(it);
    return "";
  }

  std::string addCredential(uint16_t pid, CredType type, const std::string& rawId, const std::string& rawLabel,
                            bool canUnlock) {
    Person* p = mut_(pid);
    if (!p) return "Person nicht gefunden";
    std::string id = canonicalId(type, rawId);
    if (id.empty()) return "Ungueltige Kennung";
    std::string label;
    if (auto e = cleanName(rawLabel.empty() ? std::string("Neu") : rawLabel, label); !e.empty()) return e;
    if (findByCredential(type, id)) return "Diese Kennung ist schon einer Person zugeordnet";
    if (p->creds.size() >= maxCreds_(*p)) return "Zu viele Eintraege fuer diese Person";
    p->creds.push_back(Credential{type, id, label, canUnlock});
    return "";
  }

  std::string removeCredential(CredType type, const std::string& rawId) {
    std::string id = canonicalId(type, rawId);
    for (auto& p : people_) {
      auto it = std::find_if(p.creds.begin(), p.creds.end(), [&](const Credential& c) { return c.type == type && c.id == id; });
      if (it != p.creds.end()) { p.creds.erase(it); return ""; }
    }
    return "Eintrag nicht gefunden";
  }

  std::string updateCredential(CredType type, const std::string& rawId, const std::optional<std::string>& label,
                               std::optional<bool> canUnlock) {
    std::string id = canonicalId(type, rawId);
    for (auto& p : people_)
      for (auto& c : p.creds)
        if (c.type == type && c.id == id) {
          if (label) {
            std::string l;
            if (auto e = cleanName(*label, l); !e.empty()) return e;
            c.label = l;
          }
          if (canUnlock) c.canUnlock = *canUnlock;
          return "";
        }
    return "Eintrag nicht gefunden";
  }

  /** Moves a credential to another person. */
  std::string moveCredential(CredType type, const std::string& rawId, uint16_t toPid) {
    Person* to = mut_(toPid);
    if (!to) return "Person nicht gefunden";
    std::string id = canonicalId(type, rawId);
    for (auto& p : people_) {
      auto it = std::find_if(p.creds.begin(), p.creds.end(), [&](const Credential& c) { return c.type == type && c.id == id; });
      if (it == p.creds.end()) continue;
      if (p.pid == toPid) return "";
      if (to->creds.size() >= maxCreds_(*to)) return "Zu viele Eintraege fuer diese Person";
      Credential c = *it;
      p.creds.erase(it);
      to->creds.push_back(c);
      return "";
    }
    return "Eintrag nicht gefunden";
  }

  /** Drops finger entries whose slot is no longer stored in the sensor. Returns how many were dropped. */
  size_t pruneFingers(const std::vector<uint16_t>& liveSlots) {
    size_t dropped = 0;
    for (auto& p : people_) {
      auto it = std::remove_if(p.creds.begin(), p.creds.end(), [&](const Credential& c) {
        if (c.type != CredType::Finger) return false;
        const int slot = std::atoi(c.id.c_str());
        return std::find(liveSlots.begin(), liveSlots.end(), uint16_t(slot)) == liveSlots.end();
      });
      dropped += size_t(p.creds.end() - it);
      p.creds.erase(it, p.creds.end());
    }
    return dropped;
  }

  /** Canonical id: finger = decimal number 0..255, tag/home key = upper-case hex without separators. */
  static std::string canonicalId(CredType type, const std::string& raw) {
    std::string out;
    if (type == CredType::Finger) {
      if (raw.empty() || raw.size() > 3) return "";
      int v = 0;
      for (char ch : raw) { if (ch < '0' || ch > '9') return ""; v = v * 10 + (ch - '0'); }
      if (v > 255) return "";
      return std::to_string(v);
    }
    for (char ch : raw) {
      if (ch == ':' || ch == ' ' || ch == '-') continue;
      if (ch >= 'a' && ch <= 'f') ch = char(ch - 'a' + 'A');
      if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'F'))) return "";
      out.push_back(ch);
    }
    if (out.empty() || out.size() % 2 != 0 || out.size() > 64) return "";
    return out;
  }

  /** Empty string = usable as a name or label, otherwise the reason. */
  static std::string checkLabel(const std::string& raw) { std::string out; return cleanName(raw, out); }

  static std::string toHex(const std::vector<uint8_t>& bytes) {
    static const char* d = "0123456789ABCDEF";
    std::string s;
    for (uint8_t b : bytes) { s.push_back(d[b >> 4]); s.push_back(d[b & 15]); }
    return s;
  }

  // ---- persistence: "P|pid|enabled|name" and "C|type|canUnlock|id|label", '|' '\n' '\\' escaped ----
  std::string serialize() const {
    std::string out = "V1\n";
    for (const auto& p : people_) {
      out += "P|" + std::to_string(p.pid) + "|" + (p.enabled ? "1" : "0") + "|" + esc(p.name) + "\n";
      for (const auto& c : p.creds)
        out += "C|" + std::to_string(int(c.type)) + "|" + (c.canUnlock ? "1" : "0") + "|" + esc(c.id) + "|" + esc(c.label) + "\n";
    }
    return out;
  }

  /** Replaces the content. Returns false (and leaves the model empty) on malformed data. */
  bool parse(const std::string& text) {
    people_.clear();
    if (text.empty()) return true;
    size_t pos = 0;
    bool first = true;
    while (pos < text.size()) {
      size_t nl = text.find('\n', pos);
      if (nl == std::string::npos) nl = text.size();
      std::string line = text.substr(pos, nl - pos);
      pos = nl + 1;
      if (line.empty()) continue;
      if (first) { first = false; if (line != "V1") { people_.clear(); return false; } continue; }
      auto f = split(line);
      if (f.size() == 4 && f[0] == "P") {
        Person p;
        p.pid = uint16_t(std::atoi(f[1].c_str()));
        p.enabled = f[2] == "1";
        p.name = unesc(f[3]);
        if (p.pid == 0 || find(p.pid)) { people_.clear(); return false; }
        people_.push_back(p);
      } else if (f.size() == 5 && f[0] == "C" && !people_.empty()) {
        const int t = std::atoi(f[1].c_str());
        if (t < 0 || t > 2) { people_.clear(); return false; }
        people_.back().creds.push_back(Credential{CredType(t), unesc(f[3]), unesc(f[4]), f[2] == "1"});
      } else {
        people_.clear();
        return false;
      }
    }
    return true;
  }

private:
  std::vector<Person> people_;

  static size_t maxCreds_(const Person& p) { return p.name == UNASSIGNED ? MAX_UNASSIGNED : MAX_CREDS_PER_PERSON; }

  Person* mut_(uint16_t pid) {
    for (auto& p : people_) if (p.pid == pid) return &p;
    return nullptr;
  }
  uint16_t lastPid_ = 0;
  /** Never hands out the id of a person deleted since boot: a stale page or running learn mode must not hit somebody else. */
  uint16_t nextPid_() {
    for (const auto& p : people_) lastPid_ = std::max(lastPid_, p.pid);
    do { ++lastPid_; } while (lastPid_ == 0 || find(lastPid_));   // wraps after 65535
    return lastPid_;
  }
  bool nameTaken_(const std::string& name, uint16_t exceptPid) const {
    const auto lower = [](char ch) { return ch >= 'A' && ch <= 'Z' ? char(ch + 32) : ch; };
    return std::any_of(people_.begin(), people_.end(), [&](const Person& p) {
      return p.pid != exceptPid && std::equal(p.name.begin(), p.name.end(), name.begin(), name.end(),
                                              [&](char a, char b) { return lower(a) == lower(b); });
    });
  }
  static std::string cleanName(const std::string& raw, std::string& out) {
    size_t a = 0, b = raw.size();
    while (a < b && (raw[a] == ' ' || raw[a] == '\t')) ++a;
    while (b > a && (raw[b - 1] == ' ' || raw[b - 1] == '\t')) --b;
    out = raw.substr(a, b - a);
    if (out.empty()) return "Name darf nicht leer sein";
    if (out.size() > MAX_NAME_BYTES) return "Name zu lang (hoechstens 31 Zeichen, Umlaute zaehlen doppelt)";
    for (unsigned char ch : out) if (ch < 0x20 || ch == 0x7F) return "Name enthaelt Steuerzeichen";
    return "";
  }
  static std::string esc(const std::string& s) {
    std::string o;
    for (char ch : s) {
      if (ch == '\\') o += "\\\\";
      else if (ch == '|') o += "\\p";
      else if (ch == '\n') o += "\\n";
      else o.push_back(ch);
    }
    return o;
  }
  static std::string unesc(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
      if (s[i] == '\\' && i + 1 < s.size()) {
        ++i;
        o.push_back(s[i] == 'p' ? '|' : s[i] == 'n' ? '\n' : s[i]);
      } else o.push_back(s[i]);
    }
    return o;
  }
  static std::vector<std::string> split(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i < line.size(); ++i) {
      if (line[i] == '\\' && i + 1 < line.size()) { cur.push_back(line[i]); cur.push_back(line[++i]); }
      else if (line[i] == '|') { out.push_back(cur); cur.clear(); }
      else cur.push_back(line[i]);
    }
    out.push_back(cur);
    return out;
  }
};

}  // namespace people
