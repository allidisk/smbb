#include "common/sprite_pairing.hpp"

#include <algorithm>
#include <cstdlib>

namespace smbg {

void pair_sprites(const std::vector<PairSprite>& prev, const std::vector<PairSprite>& cur, std::vector<int>& out) {
    const int nc = int(cur.size());
    out.assign(size_t(nc), -1);
    std::vector<int> pv;
    for (int j = 0; j < int(prev.size()); ++j)
        if (prev[size_t(j)].shown) pv.push_back(j);
    std::vector<char> taken(prev.size(), 0);  // previous sprites already paired (each pairs once)
    // An untaken previous sprite at exactly (x, y), preferring the same tile; -1 if none.
    auto prev_at = [&](int x, int y, int tile) {
        int found = -1;
        for (int j : pv) {
            const PairSprite& p = prev[size_t(j)];
            if (!taken[size_t(j)] && p.x == x && p.y == y) {
                if (p.tile == tile) return j;
                if (found < 0) found = j;
            }
        }
        return found;
    };
    // Objects: sprites touching or overlapping (union-find).
    std::vector<int> parent(static_cast<size_t>(nc));
    for (int i = 0; i < nc; ++i) parent[size_t(i)] = i;
    auto root = [&](int i) {
        while (parent[size_t(i)] != i) i = parent[size_t(i)] = parent[size_t(parent[size_t(i)])];
        return i;
    };
    for (int i = 0; i < nc; ++i) {
        const PairSprite& a = cur[size_t(i)];
        if (!a.shown) continue;
        for (int k = i + 1; k < nc; ++k) {
            const PairSprite& b = cur[size_t(k)];
            if (b.shown && a.x <= b.x + b.w && b.x <= a.x + a.w && a.y <= b.y + b.h && b.y <= a.y + a.h)
                parent[size_t(root(k))] = root(i);
        }
    }
    std::vector<std::vector<int>> sets;
    {
        std::vector<char> seen(static_cast<size_t>(nc), 0);
        for (int g = 0; g < nc; ++g) {
            if (!cur[size_t(g)].shown || seen[size_t(root(g))]) continue;
            seen[size_t(root(g))] = 1;
            sets.emplace_back();
            for (int i = 0; i < nc; ++i)
                if (cur[size_t(i)].shown && root(i) == root(g)) sets.back().push_back(i);
        }
    }
    // A set's best move. Touching objects share a set, and a long move can otherwise collect
    // chance matches from several of them (a Koopa beside a kicked shell took the shell's
    // place). Same tiles only break exact ties, since animation swaps tiles. -1: nothing within
    // 16 px.
    auto best_move = [&](const std::vector<int>& mem, int& bdx, int& bdy) {
        long best = -1;
        for (int m : mem)
            for (int j : pv) {
                if (taken[size_t(j)]) continue;
                const int dx = cur[size_t(m)].x - prev[size_t(j)].x, dy = cur[size_t(m)].y - prev[size_t(j)].y;
                const int d2 = dx * dx + dy * dy;
                if (d2 > 16 * 16) continue;
                int hits = 0, tiles = 0;
                for (int n : mem) {
                    const PairSprite& c = cur[size_t(n)];
                    const int pj = prev_at(c.x - dx, c.y - dy, c.tile);
                    if (pj >= 0) ++hits, tiles += prev[size_t(pj)].tile == c.tile;
                }
                if (!hits) continue;
                const long score = long(hits) * (512 - d2) * 100 + std::min(tiles, 99);
                if (score > best) best = score, bdx = dx, bdy = dy;
            }
        return best;
    };
    // Best-explained objects pair first, so an object can't take sprites another matches
    // better (an enemy column reappearing at the screen edge mustn't take its neighbour's
    // previous sprites). Sprites left over (Mario landing on a Goomba) try again on their own.
    while (!sets.empty()) {
        long top = -1;
        size_t ti = 0;
        int tdx = 0, tdy = 0;
        for (size_t k = 0; k < sets.size(); ++k) {
            int dx = 0, dy = 0;
            const long sc = best_move(sets[k], dx, dy);
            if (sc > top) top = sc, ti = k, tdx = dx, tdy = dy;
        }
        if (top < 0) break;
        std::vector<int> mem = std::move(sets[ti]), rest;
        sets.erase(sets.begin() + long(ti));
        for (int i : mem) {
            const PairSprite& c = cur[size_t(i)];
            out[size_t(i)] = prev_at(c.x - tdx, c.y - tdy, c.tile);
            if (out[size_t(i)] >= 0) taken[size_t(out[size_t(i)])] = 1;
            else rest.push_back(i);
        }
        if (!rest.empty()) sets.push_back(std::move(rest));
    }
}

}  // namespace smbg
