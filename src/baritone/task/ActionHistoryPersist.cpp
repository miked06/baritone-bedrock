#include "baritone/task/ActionHistory.h"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace baritone {
namespace {

constexpr std::size_t kMaxEntries = 4096;
constexpr std::size_t kMaxBytes = 2 * 1024 * 1024;

std::string encodeState(StateId state) {
    const BlockProps& props = BlockRegistry::get().props(state);
    std::ostringstream out;
    out << std::quoted(props.name) << ' ' << props.states.size();
    for (const auto& [key, value] : props.states) out << ' ' << std::quoted(key) << ' ' << std::quoted(value);
    return out.str();
}

StateId decodeState(std::istringstream& in) {
    std::string name;
    std::size_t states = 0;
    if (!(in >> std::quoted(name)) || !(in >> states) || states > 32 || name.empty() || name.size() > 256)
        throw std::invalid_argument("Invalid block state in history checkpoint");
    BlockProps props;
    props.name = name;
    for (std::size_t i = 0; i < states; ++i) {
        std::string key, value;
        if (!(in >> std::quoted(key) >> std::quoted(value)) || key.empty() || key.size() > 128 || value.size() > 256)
            throw std::invalid_argument("Invalid block state property in history checkpoint");
        props.states.emplace_back(std::move(key), std::move(value));
    }
    if (name == "minecraft:air" && props.states.empty()) return kAir;
    // The registry is append-only: reuse the canonical id when this exact
    // name+states pair is already known, otherwise append it once.
    auto& registry = BlockRegistry::get();
    for (std::size_t id = 1; id < registry.size(); ++id) {
        const BlockProps& known = registry.props(static_cast<StateId>(id));
        if (known.name == props.name && known.states == props.states) return static_cast<StateId>(id);
    }
    return registry.add(std::move(props));
}

}  // namespace

std::string ActionHistory::encode() const {
    std::ostringstream out;
    out << "BARITONE_HISTORY 1 " << std::quoted(identity_.name) << ' ' << identity_.dimension << ' ' << entries_.size() << '\n';
    for (const Entry& entry : entries_) {
        out << entry.id << ' ' << entry.tick << ' ' << entry.position.x << ' ' << entry.position.y << ' ' << entry.position.z
            << ' ' << (entry.undone ? 1 : 0) << ' ' << encodeState(entry.before) << ' ' << encodeState(entry.after) << '\n';
    }
    return out.str();
}

ActionHistory ActionHistory::decode(const std::string& text, const WorldIdentity& identity) {
    if (text.size() > kMaxBytes) throw std::invalid_argument("History checkpoint exceeds two MiB");
    std::istringstream in(text);
    std::string magic, name;
    int version = 0, dimension = 0;
    std::size_t count = 0;
    if (!(in >> magic >> version >> std::quoted(name) >> dimension >> count) || magic != "BARITONE_HISTORY" || version != 1 ||
        count > kMaxEntries || name.size() > 1024)
        throw std::invalid_argument("Invalid history checkpoint header");
    if (name != identity.name || dimension != identity.dimension)
        throw std::invalid_argument("History checkpoint belongs to another world/dimension");

    ActionHistory history;
    history.identity_ = identity;
    uint64_t previousId = 0;
    for (std::size_t i = 0; i < count; ++i) {
        Entry entry{};
        int undone = 0;
        if (!(in >> entry.id >> entry.tick >> entry.position.x >> entry.position.y >> entry.position.z >> undone) ||
            (undone != 0 && undone != 1) || entry.id == 0 || entry.id <= previousId)
            throw std::invalid_argument("Invalid history checkpoint entry");
        previousId = entry.id;
        entry.undone = undone != 0;
        entry.before = decodeState(in);
        entry.after = decodeState(in);
        history.entries_.push_back(entry);
        history.nextId_ = std::max(history.nextId_, entry.id + 1);
    }
    if (in >> std::ws && in.peek() != EOF) throw std::invalid_argument("Trailing history checkpoint data");
    return history;
}

void ActionHistory::save(const std::filesystem::path& file) const {
    if (file.empty()) return;
    if (!file.parent_path().empty()) std::filesystem::create_directories(file.parent_path());
    const auto tmp = file;
    const std::string text = encode();
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out.write(text.data(), static_cast<std::streamsize>(text.size()))) throw std::runtime_error("Could not write history checkpoint");
    out.flush();
    if (!out) throw std::runtime_error("Could not close history checkpoint");
}

bool ActionHistory::load(const std::filesystem::path& file, const WorldIdentity& identity) {
    clear();
    identity_ = identity;
    if (file.empty() || !std::filesystem::exists(file)) return false;
    if (std::filesystem::file_size(file) > kMaxBytes) throw std::invalid_argument("History checkpoint exceeds two MiB");
    std::ifstream input(file, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot read history checkpoint");
    *this = decode(std::string(std::istreambuf_iterator<char>(input), {}), identity);
    return true;
}

}  // namespace baritone
