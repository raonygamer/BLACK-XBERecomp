#include "mods/manifest/DependencyOrder.hpp"
#include <set>

namespace mods {
namespace {
using Edges = std::map<std::string, std::vector<std::string>>;
bool Reaches(const Edges& edges, const std::string& from, const std::string& target, std::set<std::string>& visited) {
    if (from == target) return true;
    if (!visited.insert(from).second) return false;
    for (auto& dep : edges.at(from))
        if (Reaches(edges, dep, target, visited)) return true;
    return false;
}

void Visit(const std::string& id, const Edges& edges, std::set<std::string>& seen, std::vector<std::string>& order) {
    if (!seen.insert(id).second) return;
    for (const auto& dep : edges.at(id)) Visit(dep, edges, seen, order);
    order.push_back(id);
}
}

LoadPlan Plan(const std::map<std::string, const Manifest*>& available) {
    LoadPlan plan;
    Edges edges, optional;
    for (auto& [id, mod] : available) {
        auto& required = edges[id];
        for (const auto& dep : mod->Dependencies) {
            auto it = available.find(dep.Reference);
            if (it == available.end() || !Matches(dep.Versions, it->second->Version)) {
                if (!dep.Optional) plan.Errors[id] = "requires " + dep.Reference + " " + dep.Expression;
            } else {
                (dep.Optional ? optional[id] : required).push_back(dep.Reference);
            }
        }
    }
    // Resolve hard constraints before admitting any optional ordering edge.
    std::set<std::string> visited;
    for (auto& [id, deps] : edges) {
        for (auto& dep : deps) {
            visited.clear();
            if (Reaches(edges, dep, id, visited)) {
                plan.Errors[id] = "required dependency cycle through " + dep;
                break;
            }
        }
    }
    visited.clear();
    for (auto& [id, deps] : edges) Visit(id, edges, visited, plan.Order);
    for (const auto& id : plan.Order) {
        if (plan.Errors.contains(id)) continue;
        for (const auto& dep : edges.at(id))
            if (plan.Errors.contains(dep)) { plan.Errors[id] = "unavailable dependency " + dep; break; }
    }
    for (auto& [id, deps] : optional) {
        if (plan.Errors.contains(id)) continue;
        for (const auto& dep : deps) {
            visited.clear();
            if (!plan.Errors.contains(dep) && !Reaches(edges, dep, id, visited)) edges.at(id).push_back(dep);
        }
    }
    plan.Order.clear();
    visited.clear();
    for (auto& [id, error] : plan.Errors) visited.insert(id);
    for (auto& [id, deps] : edges) Visit(id, edges, visited, plan.Order);
    return plan;
}
}
