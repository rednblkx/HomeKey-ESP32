// Build: c++ -std=c++20 -Wall -Wextra -I../main/include people_test.cpp -o people_test && ./people_test
#include "PeopleModel.hpp"
#include <cstdio>
#include <cstdlib>
using namespace people;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

int main() {
  Model m;
  uint16_t stefan = 0, gast = 0;
  CHECK(m.addPerson("  Stefan  ", &stefan).empty());
  CHECK(m.find(stefan)->name == "Stefan");
  CHECK(!m.addPerson("").empty());
  CHECK(!m.addPerson("   ").empty());
  CHECK(!m.addPerson(std::string(32, 'x')).empty());
  CHECK(m.addPerson(std::string(31, 'x')).empty());
  CHECK(!m.addPerson("a\nb").empty());
  CHECK(m.addPerson("Gast", &gast).empty());
  CHECK(gast != stefan);

  // credentials
  CHECK(m.addCredential(stefan, CredType::Finger, "3", "rechter Zeigefinger", true).empty());
  CHECK(m.addCredential(stefan, CredType::Tag, "04:a1:B2:c3", "blauer Chip", false).empty());
  CHECK(m.find(stefan)->creds[1].id == "04A1B2C3");
  CHECK(!m.addCredential(gast, CredType::Finger, "3", "x", true).empty());          // duplicate across people
  CHECK(!m.addCredential(gast, CredType::Finger, "256", "x", true).empty());        // slot out of range
  CHECK(!m.addCredential(gast, CredType::Finger, "abc", "x", true).empty());
  CHECK(!m.addCredential(gast, CredType::Tag, "ABC", "x", true).empty());          // odd hex length
  CHECK(!m.addCredential(gast, CredType::Tag, "ZZ", "x", true).empty());
  CHECK(!m.addCredential(999, CredType::Finger, "7", "x", true).empty());          // unknown person
  CHECK(m.addCredential(gast, CredType::Finger, "7", "", true).empty());           // empty label -> "Neu"
  CHECK(m.find(gast)->creds[0].label == "Neu");

  // access decisions
  CHECK(m.decide(CredType::Finger, "3") == Access::Allowed);
  CHECK(m.decide(CredType::Tag, "04A1B2C3") == Access::Blocked);                   // canUnlock=false
  CHECK(m.decide(CredType::Finger, "99") == Access::Unknown);
  CHECK(m.updateCredential(CredType::Tag, "04a1b2c3", std::nullopt, true).empty());
  CHECK(m.decide(CredType::Tag, "04A1B2C3") == Access::Allowed);
  CHECK(m.setEnabled(stefan, false).empty());
  CHECK(m.decide(CredType::Finger, "3") == Access::Blocked);                       // person disabled
  CHECK(m.decide(CredType::Finger, "7") == Access::Allowed);                       // other person unaffected
  CHECK(m.setEnabled(stefan, true).empty());

  // serialization with nasty characters
  CHECK(m.renamePerson(gast, "Gast|Eins\\Zwei").empty());
  CHECK(m.updateCredential(CredType::Finger, "7", std::string("a|b\\c"), std::nullopt).empty());
  Model m2;
  CHECK(m2.parse(m.serialize()));
  CHECK(m2.serialize() == m.serialize());
  CHECK(m2.find(gast)->name == "Gast|Eins\\Zwei");
  CHECK(m2.find(gast)->creds[0].label == "a|b\\c");
  CHECK(m2.decide(CredType::Finger, "3") == Access::Allowed);

  // corrupt data must not crash and must leave the model empty
  const char* bad[] = {"garbage", "V2\n", "V1\nP|0|1|x\n", "V1\nP|1|1|x\nP|1|1|y\n", "V1\nC|0|1|3|x\n", "V1\nP|1|1\n", "V1\nP|1|1|x\nC|9|1|3|x\n"};
  for (auto b : bad) { Model t; CHECK(!t.parse(b)); CHECK(t.all().empty()); }
  { Model t; CHECK(t.parse("")); }

  // pruning fingers that vanished from the sensor
  CHECK(m.pruneFingers({7}) == 1);
  CHECK(m.decide(CredType::Finger, "3") == Access::Unknown);
  CHECK(m.decide(CredType::Finger, "7") == Access::Allowed);
  CHECK(m.decide(CredType::Tag, "04A1B2C3") == Access::Allowed);                   // tags untouched

  // removing a person returns its credentials, ids are reusable afterwards
  std::vector<Credential> gone;
  CHECK(m.removePerson(gast, &gone).empty());
  CHECK(gone.size() == 1 && gone[0].id == "7");
  CHECK(m.decide(CredType::Finger, "7") == Access::Unknown);
  CHECK(!m.removePerson(gast).empty());
  CHECK(m.removeCredential(CredType::Tag, "04A1B2C3").empty());
  CHECK(!m.removeCredential(CredType::Tag, "04A1B2C3").empty());

  // limits
  Model big;
  for (size_t i = 0; i < Model::MAX_PEOPLE; ++i) CHECK(big.addPerson("p" + std::to_string(i)).empty());
  CHECK(!big.addPerson("zu viel").empty());
  uint16_t pid = big.all()[0].pid;
  for (size_t i = 0; i < Model::MAX_CREDS_PER_PERSON; ++i) CHECK(big.addCredential(pid, CredType::Finger, std::to_string(i), "f", true).empty());
  CHECK(!big.addCredential(pid, CredType::Finger, "200", "f", true).empty());

  // moving a credential between people
  {
    Model mv;
    uint16_t a = 0, b = 0;
    CHECK(mv.addPerson("A", &a).empty());
    CHECK(mv.addPerson("B", &b).empty());
    CHECK(mv.addCredential(a, CredType::Finger, "5", "x", true).empty());
    CHECK(mv.moveCredential(CredType::Finger, "5", b).empty());
    CHECK(mv.find(a)->creds.empty() && mv.find(b)->creds.size() == 1);
    CHECK(mv.moveCredential(CredType::Finger, "5", b).empty());
    CHECK(!mv.moveCredential(CredType::Finger, "6", b).empty());
    CHECK(!mv.moveCredential(CredType::Finger, "5", 999).empty());
  }

  // a reused sensor slot must not inherit the rights of its former owner
  {
    Model re;
    uint16_t a = 0, b = 0;
    CHECK(re.addPerson("A", &a).empty());
    CHECK(re.addPerson("B", &b).empty());
    CHECK(re.addCredential(a, CredType::Finger, "0", "alt", true).empty());
    CHECK(re.assignNewFinger(0, 0, "neu").empty());                       // board button: no person
    CHECK(re.decide(CredType::Finger, "0") == Access::Blocked);
    CHECK(re.find(a)->creds.empty());
    CHECK(re.assignNewFinger(b, 1, "Daumen").empty());
    CHECK(re.findByCredential(CredType::Finger, "1")->pid == b);
    CHECK(re.decide(CredType::Finger, "1") == Access::Allowed);
    CHECK(re.assignNewFinger(999, 2, "x").empty());                       // person deleted meanwhile
    CHECK(re.decide(CredType::Finger, "2") == Access::Blocked);
  }

  // the reserved person: always blocked, cannot be faked, holds a full sensor
  {
    Model u;
    CHECK(!u.addPerson(Model::UNASSIGNED).empty());
    uint16_t a = 0;
    CHECK(u.addPerson("A", &a).empty());
    CHECK(!u.renamePerson(a, Model::UNASSIGNED).empty());
    const uint16_t un = u.unassigned();
    CHECK(un != 0 && un == u.unassigned());
    CHECK(!u.setEnabled(un, true).empty());
    CHECK(!u.renamePerson(un, "B").empty());
    for (int i = 0; i < 200; ++i) CHECK(u.addCredential(un, CredType::Finger, std::to_string(i), "f", true).empty());
    CHECK(u.decide(CredType::Finger, "199") == Access::Blocked);
    CHECK(u.moveCredential(CredType::Finger, "199", a).empty());
    CHECK(u.decide(CredType::Finger, "199") == Access::Allowed);
    Model full;
    for (size_t i = 0; i < Model::MAX_PEOPLE; ++i) CHECK(full.addPerson("p" + std::to_string(i)).empty());
    CHECK(full.unassigned() != 0);
    Model names;   // unique names, ids are not reused
    uint16_t p1 = 0, p2 = 0;
    CHECK(names.addPerson("Ben", &p1).empty());
    CHECK(!names.addPerson("ben").empty());
    CHECK(names.renamePerson(p1, "BEN").empty());
    CHECK(names.addPerson("Carl", &p2).empty());
    CHECK(!names.renamePerson(p2, "Ben").empty());
    CHECK(names.removePerson(p2).empty());
    uint16_t p3 = 0;
    CHECK(names.addPerson("Dora", &p3).empty());
    CHECK(p3 != p2 && p3 != p1);
    Model wrap;   // ids wrap without 0 or duplicates
    CHECK(wrap.parse("V1\nP|65535|1|Z\nP|1|1|Y\n"));
    uint16_t p4 = 0;
    CHECK(wrap.addPerson("Neu", &p4).empty());
    CHECK(p4 == 2);
    Model h;
    CHECK(h.addPerson("A", &a).empty());
    CHECK(h.addCredential(h.unassigned(), CredType::Finger, "1", "f", true).empty());
    CHECK(!h.hasAssignedFingers());
    CHECK(h.moveCredential(CredType::Finger, "1", a).empty());
    CHECK(h.hasAssignedFingers());
    Model copy;
    CHECK(copy.parse(u.serialize()) && copy.unassigned() == un);
  }

  // hex helper
  CHECK(Model::toHex({0x04, 0xA1, 0x0F}) == "04A10F");
  std::printf(failures ? "%d FAILURES\n" : "all tests passed\n", failures);
  return failures ? 1 : 0;
}
