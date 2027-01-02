#include "server/rep/replication.h"
#include "server/rep/states/state_codecs.h"

// Phase 21S: QuickCourseComponentReplicatedState (slot 38, type 6044).
// Verified against NewWorld.exe build 22469132:
//   - Type UUID {EF51125A-D6D1-47A3-9924-BD00460ED911}, ctor 0x3CCDC90, marshaler vtable 0x82ACB90
//   - 1 group, chained field mask:
//     Group 0, Field 0: activeRaceSection (vtable 0x82AEEF0, writer slot[14] 0x3CF33B0, reader slot[15] 0x3D013A0):
//                       full map (changes=0, hasVersion=1, version:size64, count:size) of (u32 BE courseCrc, u8 section)

namespace soulwarden::backend::server::rep {
namespace {

constexpr unsigned kGroups = 1;

} // namespace

hub::Bytes encode_quick_course_state(const world::Entity& entity, View view, const world::WorldClock&) {
    if (view != View::owner || entity.kind != world::EntityKind::player) {
        return {};
    }
    const auto found = entity.changed.find(world::ComponentKey::quickCourse);
    const std::uint64_t version = (found != entity.changed.end() && found->second != 0) ? found->second : 1ULL;

    StateWriter state(kGroups);
    hub::Writer& out = state.field(0, 0);
    out.size(0); // full snapshot
    out.u8(1);   // hasVersion = 1 (0x61ACCA0)
    out.size64(version);
    out.size(static_cast<std::uint32_t>(entity.quickCourse.activeRaceSection.size()));
    for (const auto& [courseCrc, section] : entity.quickCourse.activeRaceSection) {
        out.u32(courseCrc);
        out.u8(section);
    }
    return state.finish();
}

} // namespace soulwarden::backend::server::rep
