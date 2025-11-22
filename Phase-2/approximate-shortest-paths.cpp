#include "graph.h"
#include <random>
#include <algorithm>
#include <queue>

// Helper to run Dijkstra from a source on the graph
// if reverse_graph is true, it traverses edges backwards (for dist_to_landmark)
void run_dijkstra_for_landmark(
    int start_node, 
    int V, 
    const std::vector<Node>& nodes,
    const std::unordered_map<int, Edge>& edges,
    std::vector<double>& dist_map,
    bool reverse_graph
) {
    // Accessing edges in reverse is tricky with current struct.
    // We build a temporary local reverse adjacency list if needed.
    std::vector<std::vector<std::pair<int, int>>> adj_ref(V);
    
    if (reverse_graph) {
        for (const auto& kv : edges) {
            const Edge& e = kv.second;
            if (e.blocked) continue;
            // Reverse the direction: node2 -> node1
            adj_ref[e.node2].push_back({e.node1, e.id});
            if (!e.oneway) {
                adj_ref[e.node1].push_back({e.node2, e.id});
            }
        }
    }

    std::priority_queue<std::pair<double, int>, std::vector<std::pair<double, int>>, std::greater<>> pq;
    
    dist_map.assign(V, __DBL_MAX__);
    dist_map[start_node] = 0;
    pq.push({0, start_node});

    while (!pq.empty()) {
        auto [d, u] = pq.top();
        pq.pop();

        if (d > dist_map[u]) continue;

        // Determine which adjacency list to use
        const auto& current_adj = reverse_graph ? adj_ref[u] : nodes[u].adj;

        for (auto& edge_pair : current_adj) {
            int v = edge_pair.first;
            int edge_id = edge_pair.second;
            
            // Manual lookup if using reverse local list, otherwise direct
            // Note: In reverse list, we stored {node1, id}. We need edge weight.
            double weight = edges.at(edge_id).length; 

            if (dist_map[u] + weight < dist_map[v]) {
                dist_map[v] = dist_map[u] + weight;
                pq.push({dist_map[v], v});
            }
        }
    }
}

void Graph::precompute_landmarks(int L) {
    if (vertices == 0) return;

    // Clear previous data
    landmarks.clear();
    dist_from_landmark.assign(L, std::vector<double>(vertices));
    dist_to_landmark.assign(L, std::vector<double>(vertices));

    // To keep track of the "Avoid" strategy logic
    // This vector stores the shortest distance from node 'i' to ANY current landmark
    std::vector<double> min_dist_to_any_landmark(vertices, __DBL_MAX__);

    // 1. Seed the first landmark randomly
    std::mt19937 rng(42); 
    std::uniform_int_distribution<int> dist(0, vertices - 1);
    int first_landmark = dist(rng);
    landmarks.push_back(first_landmark);

    // 2. Iteratively pick the rest
    for (int i = 0; i < L; ++i) {
        int current_landmark = landmarks[i];

        // A. Run Forward Dijkstra (Landmark -> All Nodes)
        // We store this in dist_from_landmark[i]
        run_dijkstra_for_landmark(current_landmark, vertices, nodes, edges, dist_from_landmark[i], false);

        // B. Run Backward Dijkstra (All Nodes -> Landmark)
        // We store this in dist_to_landmark[i]
        run_dijkstra_for_landmark(current_landmark, vertices, nodes, edges, dist_to_landmark[i], true);

        // If we have filled all landmarks, we can stop here
        if (i == L - 1) break;

        // C. "Avoid" Logic: Find the next landmark
        // We want the node that maximizes the distance to the *closest* existing landmark.
        int best_candidate = -1;
        double max_separation = -1.0;

        for (int v = 0; v < vertices; ++v) {
            double d = dist_from_landmark[i][v];
            
            // Update the running minimum distance to the set of landmarks
            if (d < min_dist_to_any_landmark[v]) {
                min_dist_to_any_landmark[v] = d;
            }

            // We want to pick the node where this minimum distance is maximized
            // (i.e., the node furthest away from the current cluster of landmarks)
            if (min_dist_to_any_landmark[v] != __DBL_MAX__ && min_dist_to_any_landmark[v] > max_separation) {
                max_separation = min_dist_to_any_landmark[v];
                best_candidate = v;
            }
        }

        // Safety check: if graph is disconnected or something went wrong
        if (best_candidate == -1) {
            // Pick a random one that isn't already a landmark
            int fallback; 
            do { fallback = dist(rng); } while(std::find(landmarks.begin(), landmarks.end(), fallback) != landmarks.end());
            best_candidate = fallback;
        }

        landmarks.push_back(best_candidate);
    }
}

double Graph::approx_shortest_distance_alt(int src, int target, double w, int use_landmarks) {
    if (src == target) return 0.0;
    
    // Priority Queue: {f_score, node_id}
    std::priority_queue<
        std::pair<double, int>, 
        std::vector<std::pair<double, int>>, 
        std::greater<>> pq;

    std::vector<double> g_score(vertices, __DBL_MAX__);
    
    g_score[src] = 0;
    
    // Initial Heuristic Calculation
    double start_h = 0;
    // Optimization: Start with Euclidean
    start_h = heuristic(src, target); 
    
    pq.push({start_h * w, src}); 

    // Local caching for speed
    int L = landmarks.size();
    
    while (!pq.empty()) {
        auto [f, u] = pq.top();
        pq.pop();

        // Lazy deletion check
        // Note: We use weighted heuristic for PQ, so strictly f > g_score[u] * w isn't always perfect check
        // but f > g_score[u] + heuristic is safer.
        // Standard check:
        if (f > g_score[u] + heuristic(u, target) * w + 1e-9) continue; 
        // If using very high w, simple g_score check is safer:
        // if (g_score[u] == __DBL_MAX__) continue; 

        if (u == target) return g_score[target];

        for (auto& edge_pair : nodes[u].adj) {
            int v = edge_pair.first;
            int edge_id = edge_pair.second;

            if (edges[edge_id].blocked) continue;

            double weight = edges[edge_id].length;
            double new_g = g_score[u] + weight;

            if (new_g < g_score[v]) {
                g_score[v] = new_g;

                // --- ALT Heuristic Calculation ---
                double h_alt = 0.0;
                
                // 1. Euclidean base (always admissible)
                double h_euc = heuristic(v, target);
                
                // 2. Landmark Triangle Inequality
                double h_land = 0.0;
                
                // We perform max over all landmarks
                for(int i=0; i<L; ++i) {
                    // Lower bound 1: dist(v, t) >= dist(v, L) - dist(t, L)
                    // Requires dist_to_landmark (node->L)
                    double d_v_L = dist_to_landmark[i][v];
                    double d_t_L = dist_to_landmark[i][target];
                    
                    if (d_v_L != __DBL_MAX__ && d_t_L != __DBL_MAX__) {
                        h_land = std::max(h_land, d_v_L - d_t_L);
                    }

                    // Lower bound 2: dist(v, t) >= dist(L, t) - dist(L, v)
                    // Requires dist_from_landmark (L->node)
                    double d_L_t = dist_from_landmark[i][target];
                    double d_L_v = dist_from_landmark[i][v];

                    if (d_L_t != __DBL_MAX__ && d_L_v != __DBL_MAX__) {
                        h_land = std::max(h_land, d_L_t - d_L_v);
                    }
                }

                // Combine heuristics (Take the max)
                double final_h = std::max(h_euc, h_land);
                
                // Weighted A* formula: f = g + w * h
                double new_f = new_g + (final_h * w);
                
                pq.push({new_f, v});
            }
        }
    }

    return -1.0; // Path not found
}