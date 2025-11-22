// Phase-2/multi_kshort_yen_balanced.cpp
#include "graph.h"
#include <vector>
#include <unordered_set>
#include <unordered_map>
#include <algorithm>
#include <cstdint>
#include <queue>
#include <iostream>

// Tunables — balanced but still bounded
static const int MAX_REMOVE_BAL = 5;        // try 1..5 consecutive edge removals
static const int SPUR_INTERVAL = 3;         // sample every SPUR_INTERVAL nodes across path
static const int POOL_CAP = 800;            // candidate pool cap
static const int ITERATIVE_PICKS = 4;       // after picking a candidate, we may generate local spurs

static inline uint64_t edge_key(int u, int v) {
    return ((uint64_t)(uint32_t)u << 32) | (uint64_t)(uint32_t)v;
}

static inline uint64_t hash_path(const std::vector<int>& path) {
    const uint64_t FNV_offset = 1469598103934665603ULL;
    const uint64_t FNV_prime  = 1099511628211ULL;
    uint64_t h = FNV_offset;
    for (int x : path) { h ^= (uint64_t)x; h *= FNV_prime; }
    return h;
}

static inline std::unordered_set<uint64_t> path_edge_set(const std::vector<int>& path) {
    std::unordered_set<uint64_t> s;
    if (path.size() < 2) return s;
    s.reserve(path.size()-1);
    for (size_t i=0;i+1<path.size();++i) s.insert(edge_key(path[i], path[i+1]));
    return s;
}

static inline double overlap_percent_set(const std::unordered_set<uint64_t>& A, const std::unordered_set<uint64_t>& B) {
    if (A.empty() || B.empty()) return 0.0;
    // compute percent of the smaller path that is overlapped
    const std::unordered_set<uint64_t> *small = &A, *big = &B;
    if (A.size() > B.size()) { small = &B; big = &A; }
    int common = 0;
    for (auto &e : *small) if (big->count(e)) ++common;
    return 100.0 * (double)common / (double)small->size();
}

std::vector<std::vector<int>> Graph::k_short_heuristic(int src, int target, int k, int overlap_threshold) {
    // final result (vectors of node ids)
    std::vector<std::vector<int>> final_selected;

    double base_len = 0.0;
    auto base = shortest_path(src, target, base_len);
    if (base.empty()) return final_selected;

    struct Cand { std::vector<int> p; double len; double penalty; };

    std::vector<Cand> selected;
    selected.reserve(k);
    selected.push_back({base, base_len});
    auto base_set = path_edge_set(base);

    std::vector<Cand> pool;
    pool.reserve(POOL_CAP);
    std::unordered_set<uint64_t> pool_seen;
    pool_seen.insert(hash_path(base));

    std::vector<int> removed; removed.reserve(8);

    int n = (int)base.size();
    for (int pos = 0; pos + 1 < n; pos += SPUR_INTERVAL) {
        for (int rem = 1; rem <= MAX_REMOVE_BAL && pos + rem < n; ++rem) {
            removed.clear();
            // block rem consecutive edges at pos..pos+rem-1
            for (int j=0;j<rem;++j) {
                int u = base[pos+j], v = base[pos+j+1];
                bool found = false;
                for (auto &adj: nodes[u].adj) {
                    if (adj.first == v) {
                        int eid = adj.second; // this is the external edge id
                        auto it = edges.find(eid);
                        if (it == edges.end()) {
                            std::cerr << "Warning: attempting to block unknown edge id " << eid << " for ("<<u<<","<<v<<")\n";
                        } else {
                            it->second.blocked = true;
                            removed.push_back(eid);
                        }
                        found = true;
                        break;
                    }
                }
                // if not found, just continue — nothing to block for that pair
            }

            double newlen = 0.0;
            auto np = shortest_path(src, target, newlen);

            // restore edges by edge id
            for (int eid : removed) {
                auto it = edges.find(eid);
                if (it != edges.end()) it->second.blocked = false;
            }

            if (np.empty()) continue;

            uint64_t h = hash_path(np);
            if (pool_seen.count(h)) continue;

            // skip if equal to any selected
            bool eq_selected = false;
            for (auto &s : selected) if (s.p == np) { eq_selected = true; break; }
            if (eq_selected) continue;

            auto np_set = path_edge_set(np);
            int overlap_count = 0;
            if (overlap_percent_set(base_set, np_set) > overlap_threshold) ++overlap_count;
            double dist_pen = (base_len > 0.0) ? ((newlen - base_len) / base_len + 0.1) : (newlen + 0.1);
            double penalty = overlap_count * dist_pen;

            pool.emplace_back(Cand{np, newlen, penalty});
            pool_seen.insert(h);

            if ((int)pool.size() >= POOL_CAP) break;
        }
        if ((int)pool.size() >= POOL_CAP) break;
    }

    // sort pool by penalty then length
    std::sort(pool.begin(), pool.end(), [](const Cand &a, const Cand &b){
        if (a.penalty == b.penalty) return a.len < b.len;
        return a.penalty < b.penalty;
    });

    size_t idx = 0;
    while ((int)selected.size() < k && idx < pool.size()) {
        Cand cand = std::move(pool[idx++]);
        bool dup = false;
        for (auto &s : selected) if (s.p == cand.p) { dup = true; break; }
        if (dup) continue;

        selected.push_back(cand);
        auto cand_set = path_edge_set(cand.p);

        // local spurs
        for (int r=0; r<ITERATIVE_PICKS && (int)pool.size() < POOL_CAP; ++r) {
            int m = (int)cand.p.size();
            if (m < 2) break;
            int step = std::max(1, m/10);
            for (int pos=0; pos+1 < m; pos += step) {
                for (int rem=1; rem<=3 && pos+rem < m; ++rem) {
                    removed.clear();
                    for (int j=0;j<rem;++j) {
                        int u=cand.p[pos+j], v=cand.p[pos+j+1];
                        for (auto &adj: nodes[u].adj) {
                            if (adj.first == v) {
                                int eid = adj.second;
                                auto it = edges.find(eid);
                                if (it == edges.end()) {
                                    std::cerr << "Warning: attempting to block unknown edge id " << eid << " for ("<<u<<","<<v<<")\n";
                                } else {
                                    it->second.blocked = true;
                                    removed.push_back(eid);
                                }
                                break;
                            }
                        }
                    }

                    double newlen = 0.0;
                    auto np = this->shortest_path(src, target, newlen);

                    for (int eid : removed) {
                        auto it = edges.find(eid);
                        if (it != edges.end()) it->second.blocked = false;
                    }

                    if (np.empty()) continue;

                    bool same=false;
                    for (auto &s: selected) if (s.p==np) { same=true; break; }
                    if (same) continue;

                    uint64_t h = hash_path(np);
                    if (pool_seen.count(h)) continue;

                    auto np_set = path_edge_set(np);
                    int overlap_count = 0;
                    if (overlap_percent_set(cand_set, np_set) > overlap_threshold) ++overlap_count;
                    double dist_pen = (base_len > 0.0) ? ((newlen - base_len) / base_len + 0.1) : (newlen + 0.1);
                    double penalty = overlap_count * dist_pen;

                    pool.emplace_back(Cand{np, newlen, penalty});
                    pool_seen.insert(h);

                    if ((int)pool.size() >= POOL_CAP) break;
                }
                if ((int)pool.size() >= POOL_CAP) break;
            }
        }

        if (idx < pool.size()) {
            std::sort(pool.begin()+idx, pool.end(), [](const Cand &a, const Cand &b){
                if (a.penalty == b.penalty) return a.len < b.len;
                return a.penalty < b.penalty;
            });
        }
    }

    // sort selected by length ascending (shortest path first)
    std::sort(selected.begin(), selected.end(), [](const Cand &a, const Cand &b){
        return a.len < b.len;
    });

    final_selected.reserve(selected.size());
    for (auto &s : selected) final_selected.push_back(s.p);
    return final_selected;
}
