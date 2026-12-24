// TEST-ONLY autopilot (ADR 0049): see road.h.
#include "road.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <queue>
#include <unordered_map>

namespace autopilot {
namespace {

constexpr std::uint32_t kWorld = 0x00330288, kRouteChunk = 0x00034149;
constexpr std::uint32_t kSlice = 112, kRecord = 20;

float Dist2(const Vec& a, const Vec& b) { return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y); }
float Dist(const Vec& a, const Vec& b) { return std::sqrt(Dist2(a, b)); }

bool IsSlice(const Ram& ram, std::uint32_t a) {
  if (a + kSlice > ram.size) return false;
  const float x = ram.Read<float>(a), y = ram.Read<float>(a + 4), z = ram.Read<float>(a + 8), width = ram.Read<float>(a + 24), s = ram.Read<float>(a + 40);
  return std::fabs(x) < 5000 && std::fabs(y) < 5000 && std::fabs(z) < 1000 && (std::fabs(x) > 0.5f || std::fabs(y) > 0.5f) && s > -500 && s < 30000 && width > 0.5f && width < 80;
}
bool Follows(const Ram& ram, std::uint32_t a, std::uint32_t b) {
  const float dx = ram.Read<float>(b) - ram.Read<float>(a), dy = ram.Read<float>(b + 4) - ram.Read<float>(a + 4);
  const float step = std::sqrt(dx * dx + dy * dy), ds = ram.Read<float>(b + 40) - ram.Read<float>(a + 40);
  return step > 0.01f && step < 70 && ds > 0.01f && ds < 70;
}

// ---- the road graph ----
struct Node {
  Vec at;
  float hx = 0, hy = 0;  // the road's direction there (its sense does not matter)
  int array = 0;
};
struct Edge {
  int to = 0;
  float cost = 0;
};
struct Graph {
  std::vector<Node> nodes;
  std::vector<std::vector<Edge>> edges;
  std::unordered_map<long long, std::vector<int>> grid;
  static constexpr float kCell = 40.0f;
  static long long Key(int x, int y) { return (static_cast<long long>(x) << 32) ^ static_cast<std::uint32_t>(y); }
  template <class F>
  void Near(const Vec& p, float radius, F&& f) const {
    const int reach = static_cast<int>(std::ceil(radius / kCell));
    const int cx = static_cast<int>(std::floor(p.x / kCell)), cy = static_cast<int>(std::floor(p.y / kCell));
    for (int x = cx - reach; x <= cx + reach; ++x)
      for (int y = cy - reach; y <= cy + reach; ++y)
        if (const auto it = grid.find(Key(x, y)); it != grid.end())
          for (const int n : it->second)
            if (Dist2(nodes[static_cast<std::size_t>(n)].at, p) <= radius * radius) f(n);
  }
  void Link(int a, int b, float factor) {
    if (a == b) return;
    const float cost = Dist(nodes[static_cast<std::size_t>(a)].at, nodes[static_cast<std::size_t>(b)].at) * factor;
    edges[static_cast<std::size_t>(a)].push_back({b, cost});
    edges[static_cast<std::size_t>(b)].push_back({a, cost});
  }
};

Graph MakeGraph(const std::vector<std::vector<Vec>>& roads) {
  Graph g;
  std::vector<int> ends;
  for (std::size_t r = 0; r < roads.size(); ++r) {
    const auto& road = roads[r];
    const int first = static_cast<int>(g.nodes.size());
    for (std::size_t i = 0; i < road.size(); ++i) {
      const Vec& a = road[i ? i - 1 : 0];
      const Vec& b = road[std::min(i + 1, road.size() - 1)];
      const float len = std::max(0.001f, Dist(a, b));
      g.nodes.push_back({road[i], (b.x - a.x) / len, (b.y - a.y) / len, static_cast<int>(r)});
    }
    if (road.empty()) continue;
    ends.push_back(first);
    ends.push_back(static_cast<int>(g.nodes.size()) - 1);
  }
  g.edges.resize(g.nodes.size());
  for (std::size_t i = 0; i < g.nodes.size(); ++i) {
    const Vec& at = g.nodes[i].at;
    g.grid[Graph::Key(static_cast<int>(std::floor(at.x / Graph::kCell)), static_cast<int>(std::floor(at.y / Graph::kCell)))].push_back(static_cast<int>(i));
    if (i && g.nodes[i - 1].array == g.nodes[i].array) g.Link(static_cast<int>(i - 1), static_cast<int>(i), 1.0f);
  }
  // where arrays run side by side or one continues another: the same direction, the same height
  const auto parallel = [&](int a, int b, float least) {
    const Node &p = g.nodes[static_cast<std::size_t>(a)], &q = g.nodes[static_cast<std::size_t>(b)];
    return std::fabs(p.at.z - q.at.z) < 5.0f && std::fabs(p.hx * q.hx + p.hy * q.hy) > least;
  };
  for (std::size_t i = 0; i < g.nodes.size(); ++i) {
    const int a = static_cast<int>(i);
    g.Near(g.nodes[i].at, 8.0f, [&](int b) {
      if (b > a && g.nodes[static_cast<std::size_t>(b)].array != g.nodes[i].array && parallel(a, b, 0.85f)) g.Link(a, b, 1.3f);
    });
  }
  for (const int a : ends) {  // an array's end: the nearest point of each other array within 30 m carries on
    std::map<int, std::pair<float, int>> best;
    g.Near(g.nodes[static_cast<std::size_t>(a)].at, 30.0f, [&](int b) {
      const int other = g.nodes[static_cast<std::size_t>(b)].array;
      if (other == g.nodes[static_cast<std::size_t>(a)].array || !parallel(a, b, 0.6f)) return;
      const float d = Dist2(g.nodes[static_cast<std::size_t>(a)].at, g.nodes[static_cast<std::size_t>(b)].at);
      if (const auto it = best.find(other); it == best.end() || d < it->second.first) best[other] = {d, b};
    });
    for (const auto& [array, found] : best) g.Link(a, found.second, 1.3f);
  }
  return g;
}

// Shortest paths from one node, no further than `limit`.
struct Paths {
  std::unordered_map<int, std::pair<float, int>> at;  // node -> cost, previous node
  void From(const Graph& g, int start, float limit) {
    at.clear();
    using Item = std::pair<float, int>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
    at[start] = {0.0f, -1};
    open.push({0.0f, start});
    while (!open.empty()) {
      const auto [cost, n] = open.top();
      open.pop();
      if (cost > at[n].first) continue;
      for (const Edge& e : g.edges[static_cast<std::size_t>(n)]) {
        const float next = cost + e.cost;
        if (next > limit) continue;
        const auto it = at.find(e.to);
        if (it != at.end() && it->second.first <= next) continue;
        at[e.to] = {next, n};
        open.push({next, e.to});
      }
    }
  }
};

std::vector<Vec> Resample(const std::vector<Vec>& in, bool closed) {
  std::vector<Vec> out;
  if (in.size() < 2) return out;
  const std::size_t n = in.size(), last = closed ? n : n - 1;
  float carry = 0;
  for (std::size_t i = 0; i < last; ++i) {
    const Vec &a = in[i], &b = in[(i + 1) % n];
    const float len = Dist(a, b);
    for (float s = carry; s < len; s += kSpacing) {
      const float t = s / std::max(len, 0.001f);
      out.push_back({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t});
    }
    carry = len < carry ? carry - len : kSpacing - std::fmod(len - carry, kSpacing);
    if (carry >= kSpacing) carry -= kSpacing;
  }
  // smooth the joins between arrays (two passes of a 1-2-1 filter)
  for (int pass = 0; pass < 2 && out.size() > 2; ++pass) {
    const std::vector<Vec> old = out;
    const std::size_t m = old.size();
    for (std::size_t i = closed ? 0 : 1; i < (closed ? m : m - 1); ++i) {
      const Vec &a = old[(i + m - 1) % m], &b = old[i], &c = old[(i + 1) % m];
      out[i] = {(a.x + 2 * b.x + c.x) / 4, (a.y + 2 * b.y + c.y) / 4, (a.z + 2 * b.z + c.z) / 4};
    }
  }
  return out;
}

}  // namespace

std::uint32_t PlayerCar(const Ram& ram) {
  const std::uint32_t world = ram.Read<std::uint32_t>(kWorld);
  if (!world || (world & 0x1FFFFFFFu) + 92 > ram.size) return 0;
  const float x = ram.Read<float>(kPosition), y = ram.Read<float>(kPosition + 4);
  for (std::uint32_t i = 0; i < 12; ++i) {
    const std::uint32_t car = ram.Read<std::uint32_t>(world + 44 + 4 * i);
    if (car < 0x100000 || (car & 0x1FFFFFFFu) + 2048 > ram.size) continue;
    if (std::fabs(ram.Read<float>(car + 96) - x) < 10 && std::fabs(ram.Read<float>(car + 100) - y) < 10) return car;
  }
  return 0;
}

std::vector<std::vector<Vec>> RoadArrays(const Ram& ram) {
  std::vector<std::vector<Vec>> roads;
  std::vector<bool> used(ram.size / 4 + 1);
  for (std::uint32_t a = 0x00100000; a + kSlice <= ram.size; a += 4) {
    if (used[a / 4] || !IsSlice(ram, a) || (IsSlice(ram, a - kSlice) && Follows(ram, a - kSlice, a))) continue;
    std::vector<Vec> road;
    for (std::uint32_t b = a;; b += kSlice) {
      used[b / 4] = true;
      road.push_back({ram.Read<float>(b), ram.Read<float>(b + 4), ram.Read<float>(b + 8)});
      if (!IsSlice(ram, b + kSlice) || !Follows(ram, b, b + kSlice)) break;
    }
    if (road.size() >= 4) roads.push_back(std::move(road));
  }
  return roads;
}

Route RaceRoute(const Ram& ram) {
  Route route;
  const std::uint32_t car = PlayerCar(ram);
  if (!car) return route;
  const std::uint32_t here = ram.Read<std::uint32_t>(car + 2024) & 0x1FFFFFFFu;  // the route record the car is at
  std::uint32_t first = 0, count = 0;
  for (std::uint32_t k = 0; k < 4000 && here >= 8 + k * kRecord; ++k) {
    const std::uint32_t header = here - 8 - k * kRecord;
    if (ram.Read<std::uint32_t>(header) != kRouteChunk) continue;
    const std::uint32_t bytes = ram.Read<std::uint32_t>(header + 4);
    if (bytes % kRecord == 0 && bytes > k * kRecord && header + 8 + bytes <= ram.size) {
      first = header + 8;
      count = bytes / kRecord;
    }
    break;
  }
  for (std::uint32_t i = 0; i < count; ++i) {
    const Vec p{ram.Read<float>(first + i * kRecord), ram.Read<float>(first + i * kRecord + 4), 0};
    if (std::fabs(p.x) < 20000 && std::fabs(p.y) < 20000) route.points.push_back(p);
  }
  if (route.points.size() < 4) {
    route.points.clear();
    return route;
  }
  route.closed = Dist(route.points.front(), route.points.back()) < 200;
  if (route.closed && Dist(route.points.front(), route.points.back()) < 5) route.points.pop_back();
  return route;
}

Line MatchRoute(const std::vector<std::vector<Vec>>& roads, const Route& route, std::string* report) {
  Line line;
  const Graph g = MakeGraph(roads);
  const std::size_t n = route.points.size();
  if (g.nodes.empty() || n < 4) return line;
  struct Candidate {
    int node = 0;
    float cost = 0;
    int back = -1;
    std::vector<int> path;  // from the previous point's chosen candidate
  };
  struct Step {
    std::size_t point = 0;
    std::vector<Candidate> c;
  };
  std::vector<Step> steps;
  int skipped = 0;
  Paths paths;
  // a lap is matched with its first points appended again, so that the seam has both neighbours
  const std::size_t total = route.closed ? n + 6 : n;
  for (std::size_t k = 0; k < total; ++k) {
    const Vec& at = route.points[k % n];
    const Vec& before = route.points[route.closed ? (k + n - 1) % n : (k ? k - 1 : 0)];
    const Vec& after = route.points[route.closed ? (k + 1) % n : std::min(k + 1, n - 1)];
    const float len = std::max(0.001f, Dist(before, after));
    const float dx = (after.x - before.x) / len, dy = (after.y - before.y) / len;
    std::map<int, std::pair<float, int>> nearest;  // per array: the nearest road point that runs the route's way
    g.Near(at, 90.0f, [&](int node) {
      const Node& p = g.nodes[static_cast<std::size_t>(node)];
      if (std::fabs(p.hx * dx + p.hy * dy) < 0.6f) return;
      const float d = Dist2(p.at, at);
      if (const auto it = nearest.find(p.array); it == nearest.end() || d < it->second.first) nearest[p.array] = {d, node};
    });
    Step step;
    step.point = k;
    for (const auto& [array, found] : nearest) step.c.push_back({found.second, found.first / (2.0f * 20.0f * 20.0f), -1, {}});
    if (step.c.empty()) {
      ++skipped;
      continue;
    }
    if (!steps.empty()) {
      const Step& last = steps.back();
      float leg = 0;  // the route's own distance between the two points
      for (std::size_t j = last.point; j < k; ++j) leg += Dist(route.points[j % n], route.points[(j + 1) % n]);
      std::vector<float> best(step.c.size(), 1e30f);
      std::vector<int> from(step.c.size(), -1);
      std::vector<std::vector<int>> way(step.c.size());
      for (std::size_t i = 0; i < last.c.size(); ++i) {
        paths.From(g, last.c[i].node, leg * 1.6f + 150.0f);
        for (std::size_t j = 0; j < step.c.size(); ++j) {
          const auto it = paths.at.find(step.c[j].node);
          if (it == paths.at.end()) continue;
          const float cost = last.c[i].cost + std::fabs(it->second.first - leg) / 15.0f;
          if (cost >= best[j]) continue;
          best[j] = cost;
          from[j] = static_cast<int>(i);
          way[j].clear();
          for (int node = step.c[j].node; node >= 0; node = paths.at[node].second) way[j].push_back(node);
          std::reverse(way[j].begin(), way[j].end());
        }
      }
      std::vector<Candidate> reached;
      for (std::size_t j = 0; j < step.c.size(); ++j)
        if (from[j] >= 0) reached.push_back({step.c[j].node, step.c[j].cost + best[j], from[j], std::move(way[j])});
      if (reached.empty()) {  // no road from the last point to here: leave this one out
        ++skipped;
        continue;
      }
      step.c = std::move(reached);
    }
    steps.push_back(std::move(step));
  }
  if (steps.size() < 4) return line;
  std::size_t pick = 0;
  for (std::size_t j = 1; j < steps.back().c.size(); ++j)
    if (steps.back().c[j].cost < steps.back().c[pick].cost) pick = j;
  std::vector<std::size_t> chosen(steps.size());
  for (std::size_t s = steps.size(); s-- > 0;) {
    chosen[s] = pick;
    const int back = steps[s].c[pick].back;
    if (s && back >= 0) pick = static_cast<std::size_t>(back);
  }
  // a lap: from the matched point at route index 3 to its repeat at n + 3
  std::size_t fromStep = 0, toStep = steps.size() - 1;
  if (route.closed) {
    while (fromStep + 1 < steps.size() && steps[fromStep].point < 3) ++fromStep;
    for (toStep = fromStep; toStep + 1 < steps.size() && steps[toStep].point < steps[fromStep].point + n;) ++toStep;
  }
  std::vector<int> nodes{steps[fromStep].c[chosen[fromStep]].node};
  float longest = 0;
  for (std::size_t s = fromStep + 1; s <= toStep; ++s)
    for (std::size_t i = 1; i < steps[s].c[chosen[s]].path.size(); ++i) {
      const int node = steps[s].c[chosen[s]].path[i];
      // a step straight back over a point just passed is a spur of the matching, not road: cut it out
      const std::size_t look = nodes.size() > 30 ? nodes.size() - 30 : 0;
      const auto seen = std::find(nodes.begin() + static_cast<std::ptrdiff_t>(look), nodes.end(), node);
      if (seen != nodes.end())
        nodes.erase(seen + 1, nodes.end());
      else
        nodes.push_back(node);
    }
  if (route.closed && nodes.size() > 1 && nodes.front() == nodes.back()) nodes.pop_back();
  std::vector<Vec> points;
  for (const int node : nodes) points.push_back(g.nodes[static_cast<std::size_t>(node)].at);
  for (std::size_t i = 1; i < points.size(); ++i) longest = std::max(longest, Dist(points[i - 1], points[i]));
  line.closed = route.closed;
  line.p = Resample(points, route.closed);
  if (report) {
    char text[200];
    std::snprintf(text, sizeof text, "%zu road arrays, %zu route points (%d skipped), %s, line %.0f m, longest step %.0f m", roads.size(), n, skipped,
                  route.closed ? "laps" : "point to point", line.Length(), longest);
    *report = text;
  }
  return line;
}

bool BuildLine(const Ram& ram, Line& line, std::string& report) {
  const Route route = RaceRoute(ram);
  if (route.points.empty()) {
    report = "no race route in the game's memory";
    return false;
  }
  const auto roads = RoadArrays(ram);
  line = MatchRoute(roads, route, &report);
  if (line.p.size() < 50) {
    report = "no line could be matched to the route (" + std::to_string(roads.size()) + " road arrays)";
    return false;
  }
  return true;
}

}  // namespace autopilot
