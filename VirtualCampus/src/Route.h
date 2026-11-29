// Route.h - walking directions over the campus roads and footpaths (Dijkstra's shortest path).
//
//   graph   : every road / footpath polyline, cut into pieces of at most 10 m; points closer than
//             0.5 m become one node, and nodes of different roads within 3 m are joined (roads in the
//             map data that touch without sharing a point)
//   search  : from the walker to the building's entrance (middle of its longest wall). The first and
//             last legs, off the network, are straight lines; they count double in the search so the
//             route stays on the paths as long as it can
//   drawing : a ribbon just above the ground with arrows moving towards the destination (pattern 7)
#pragma once
#include "Campus.h"
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <queue>
#include <unordered_map>
#include <vector>

class Router {
public:
    bool active = false;
    int building = -1;                   // destination building
    std::vector<glm::vec2> path;         // walker -> ... -> entrance
    float length = 0;                    // metres
    Mesh mesh;

    void build(const Campus& c) {
        nodes.clear(); adj.clear();
        std::unordered_map<uint64_t, int> snap;
        auto key = [](float x, float y, float cell) {
            return (uint64_t(uint32_t(int32_t(std::floor(x / cell)))) << 32) | uint32_t(int32_t(std::floor(y / cell)));
        };
        auto nodeAt = [&](glm::vec2 p) {
            uint64_t k = key(p.x, p.y, 0.5f);
            auto it = snap.find(k);
            if (it != snap.end()) return it->second;
            int id = (int)nodes.size();
            nodes.push_back(p); adj.emplace_back();
            snap[k] = id;
            return id;
        };
        for (const RoadInfo& r : c.roads)
            for (size_t k = 0; k + 1 < r.path.size(); ++k) {
                glm::vec2 a = r.path[k], b = r.path[k + 1];
                int n = std::max(1, int(std::ceil(glm::distance(a, b) / 10.0f)));
                int prev = nodeAt(a);
                for (int s = 1; s <= n; ++s) {
                    int cur = nodeAt(glm::mix(a, b, float(s) / n));
                    link(prev, cur);
                    prev = cur;
                }
            }
        // join nearby nodes of different roads (spatial hash with 3 m cells)
        std::unordered_map<uint64_t, std::vector<int>> grid;
        for (size_t i = 0; i < nodes.size(); ++i) grid[key(nodes[i].x, nodes[i].y, 3.0f)].push_back((int)i);
        for (size_t i = 0; i < nodes.size(); ++i) {
            int cx = (int)std::floor(nodes[i].x / 3.0f), cy = (int)std::floor(nodes[i].y / 3.0f);
            for (int dx = -1; dx <= 1; ++dx)
                for (int dy = -1; dy <= 1; ++dy) {
                    auto it = grid.find((uint64_t(uint32_t(cx + dx)) << 32) | uint32_t(cy + dy));
                    if (it == grid.end()) continue;
                    for (int j : it->second)
                        if (j > (int)i && glm::distance(nodes[i], nodes[j]) < 3.0f && !linked((int)i, j)) link((int)i, j);
                }
        }
        std::printf("Route graph: %zu nodes\n", nodes.size());
    }

    // Where people walk in: 3 m in front of the middle of the longest outside wall (where the porch is),
    // or the nearest free spot around the building if that is blocked.
    static glm::vec2 entrance(const Campus& c, int bi, glm::vec2* facing = nullptr) {
        const BuildingInfo& b = c.buildings[bi];
        float longest = -1; glm::vec2 best = (b.bmin + b.bmax) * 0.5f, n(0, 1);
        for (size_t k = 0; k < b.outer.size(); ++k) {
            glm::vec2 p0 = b.outer[k], p1 = b.outer[(k + 1) % b.outer.size()], d = p1 - p0;
            float len = glm::length(d);
            if (len <= longest || len < 1e-3f) continue;
            longest = len; best = (p0 + p1) * 0.5f;
            n = glm::vec2(d.y, -d.x) / len;                  // outward (outer ring is counter-clockwise)
        }
        for (float off : {3.0f, 4.5f, 6.5f}) {
            glm::vec2 p = best + n * off;
            if (!c.collides(p)) { if (facing) *facing = -n; return p; }
        }
        glm::vec2 ctr = (b.bmin + b.bmax) * 0.5f;
        float rad = glm::length(b.bmax - b.bmin) * 0.5f;
        for (float r = 4; r < 200; r += 2)
            for (int k = 0; k < 16; ++k) {
                float a = k * 0.3927f;
                glm::vec2 p = ctr + glm::vec2(std::cos(a), std::sin(a)) * (rad + r);
                if (!c.collides(p)) { if (facing) *facing = glm::normalize(ctr - p); return p; }
            }
        if (facing) *facing = -n;
        return best + n * 3.0f;
    }

    bool find(const Campus& c, glm::vec2 from, int bi) {
        clear();
        if (bi < 0 || bi >= (int)c.buildings.size() || nodes.empty()) return false;
        glm::vec2 goal = entrance(c, bi);
        const float INF = 1e30f;
        std::vector<float> dist(nodes.size(), INF);
        std::vector<int> prev(nodes.size(), -1);
        using QE = std::pair<float, int>;
        std::priority_queue<QE, std::vector<QE>, std::greater<QE>> pq;
        // virtual start: every node within 60 m of the walker (or the nearest one)
        int nearest = 0;
        for (size_t i = 0; i < nodes.size(); ++i) {
            float d = glm::distance(from, nodes[i]);
            if (d < glm::distance(from, nodes[nearest])) nearest = (int)i;
            if (d < 60.0f) { dist[i] = 2.0f * d; pq.push({dist[i], (int)i}); }
        }
        if (pq.empty()) { dist[nearest] = 2.0f * glm::distance(from, nodes[nearest]); pq.push({dist[nearest], nearest}); }
        while (!pq.empty()) {
            auto [d, u] = pq.top(); pq.pop();
            if (d > dist[u]) continue;
            for (const auto& e : adj[u])
                if (d + e.second < dist[e.first]) { dist[e.first] = d + e.second; prev[e.first] = u; pq.push({dist[e.first], e.first}); }
        }
        int best = -1; float bestCost = INF;
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (dist[i] >= INF) continue;
            float cost = dist[i] + 2.0f * glm::distance(nodes[i], goal);
            if (cost < bestCost) { bestCost = cost; best = (int)i; }
        }
        // straight there if that is shorter than any way over the network
        if (best < 0 || 2.0f * glm::distance(from, goal) <= bestCost) path = {from, goal};
        else {
            for (int v = best; v >= 0; v = prev[v]) path.push_back(nodes[v]);
            path.push_back(from);
            std::reverse(path.begin(), path.end());
            path.push_back(goal);
        }
        length = 0;
        for (size_t k = 0; k + 1 < path.size(); ++k) length += glm::distance(path[k], path[k + 1]);
        building = bi;
        active = true;
        buildMesh();
        return true;
    }

    void clear() { active = false; building = -1; path.clear(); length = 0; }

private:
    std::vector<glm::vec2> nodes;
    std::vector<std::vector<std::pair<int, float>>> adj;

    void link(int a, int b) {
        if (a == b) return;
        float d = glm::distance(nodes[a], nodes[b]);
        adj[a].push_back({b, d});
        adj[b].push_back({a, d});
    }
    bool linked(int a, int b) const {
        for (const auto& e : adj[a]) if (e.first == b) return true;
        return false;
    }

    void buildMesh() {
        MeshBuilder mb;
        const float y = 0.3f, hw = 0.8f;
        glm::vec3 up(0, 1, 0);
        glm::vec4 col(1, 1, 1, 0);
        float u = 0;
        for (size_t k = 0; k + 1 < path.size(); ++k) {
            glm::vec2 a = path[k], b = path[k + 1], d = b - a;
            float len = glm::length(d);
            if (len < 1e-3f) continue;
            glm::vec2 s = glm::vec2(-d.y, d.x) / len * hw;
            float u0 = u / 3.0f, u1 = (u + len) / 3.0f;          // one arrow every 3 m
            mb.quad({{a.x - s.x, y, a.y - s.y}, up, {u0, 0}, col}, {{b.x - s.x, y, b.y - s.y}, up, {u1, 0}, col},
                    {{b.x + s.x, y, b.y + s.y}, up, {u1, 1}, col}, {{a.x + s.x, y, a.y + s.y}, up, {u0, 1}, col});
            // round joint at the end of the piece, so bends have no gaps
            for (int j = 0; j < 10; ++j) {
                float a0 = j * 0.6283185f, a1 = (j + 1) * 0.6283185f;
                mb.tri({{b.x, y - 0.01f, b.y}, up, {u1, 0.5f}, col},
                       {{b.x + hw * std::cos(a0), y - 0.01f, b.y + hw * std::sin(a0)}, up, {u1, 0.5f}, col},
                       {{b.x + hw * std::cos(a1), y - 0.01f, b.y + hw * std::sin(a1)}, up, {u1, 0.5f}, col});
            }
            u += len;
        }
        mesh.upload(mb.v);
    }
};
