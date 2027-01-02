#include "ToolOrderUtils.hpp"
#include "libslic3r/MultiNozzleUtils.hpp"
#include <numeric>
#include <queue>
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <optional>
#include <memory>
#include <mutex>
#include <limits>
#include <functional>
#include <boost/multiprecision/fwd.hpp>
#include <iterator>
#include <set>
#include <map>
#include <cmath>
#include <boost/multiprecision/cpp_int.hpp>
#include <vector>
#include <unordered_map>
#include <utility>
#include <unordered_set>
#include <tbb/parallel_for.h>
#include <Eigen/Core>

namespace Slic3r
{
// ==================== MaxFlowWithLowerBounds ====================
    struct MaxFlowWithLowerBounds {
    public:

        void add_edge(int from, int to, int capacity);

        bool bfs();
        int dfs(int u, int f);
        int solve(std::vector<int>& matching);

    public:
        std::vector<int> l_nodes;
        std::vector<int> r_nodes;
        std::vector<Edge> edges;
        std::vector<std::vector<int>> adj;
        std::vector<int> level;
        std::vector<int> it;

        int total_nodes{ -1 };
        int source_id{ -1 };
        int sink_id{ -1 };
    };

    void MaxFlowWithLowerBounds::add_edge(int from, int to, int capacity)
    {
        adj[from].emplace_back(edges.size());
        edges.emplace_back(from, to, capacity, 0);
        // also add the reverse residual edge with zero capacity
        adj[to].emplace_back(edges.size());
        edges.emplace_back(to, from, 0, 0);
    }

    bool MaxFlowWithLowerBounds::bfs() {
        level.assign(total_nodes, -1);
        std::queue<int> q;
        q.push(source_id);
        level[source_id] = 0;

        while (!q.empty()) {
            int u = q.front(); q.pop();
            for (int eid : adj[u]) {
                Edge &e = edges[eid];
                if (e.flow < e.capacity && level[e.to] == -1) {
                    level[e.to] = level[u] + 1;
                    q.push(e.to);
                }
            }
        }
        return level[sink_id] != -1;
    }

    int MaxFlowWithLowerBounds::dfs(int u, int f) {
        if (u == sink_id) return f;
        for (int &i = it[u]; i < (int)adj[u].size(); ++i) {
            int eid = adj[u][i];
            Edge &e = edges[eid];
            if (e.flow < e.capacity && level[e.to] == level[u] + 1) {
                int pushed = dfs(e.to, std::min(f, e.capacity - e.flow));
                if (pushed > 0) {
                    e.flow += pushed;
                    edges[eid ^ 1].flow -= pushed;
                    return pushed;
                }
            }
        }
        return 0;
    }

    int MaxFlowWithLowerBounds::solve(std::vector<int>& matching) {
        int flow = 0;
        while (bfs()) {
            it.assign(total_nodes, 0);
            while (int pushed = dfs(source_id, MaxFlowGraph::INF))
                flow += pushed;
        }

        int L = l_nodes.size();
        int R = r_nodes.size();
        // collect l-r matches
        matching.resize(l_nodes.size(), MaxFlowGraph::INVALID_ID);
        for (int u = 0; u < L; ++u) {
            for (int eid : adj[u]) {
                Edge &e = edges[eid];
                if (e.flow > 0 && e.to >= L && e.to < L + R) {
                    matching[e.from] = e.to - L;
                }
            }
        }
        return flow;
    }

// ==================== MinCostMaxFlow ====================
    struct MinCostMaxFlow {
    public:
        std::vector<int> solve();
        void add_edge(int from, int to, int capacity, int cost);
        bool spfa(int source, int sink);
        int get_distance(int idx_in_left, int idx_in_right);

        std::vector<std::vector<float>> matrix;
        std::vector<int> l_nodes;
        std::vector<int> r_nodes;
        std::vector<Edge> edges;
        std::vector<std::vector<int>> adj;

        int total_nodes{ -1 };
        int source_id{ -1 };
        int sink_id{ -1 };
    };

    std::vector<int> MinCostMaxFlow::solve()
    {
        while (spfa(source_id, sink_id));

        std::vector<int>matching(l_nodes.size(), MaxFlowGraph::INVALID_ID);
        // to get the match info, just traverse the left nodes and
        // check the edges with flow > 0 and linked to right nodes
        for (int u = 0; u < l_nodes.size(); ++u) {
            for (int eid : adj[u]) {
                Edge& e = edges[eid];
                if (e.flow > 0 && e.to >= l_nodes.size() && e.to < l_nodes.size() + r_nodes.size())
                    matching[e.from] = r_nodes[e.to - l_nodes.size()];
            }
        }

        return matching;
    }

    void MinCostMaxFlow::add_edge(int from, int to, int capacity, int cost)
    {
        adj[from].emplace_back(edges.size());
        edges.emplace_back(from, to, capacity, cost);
        //also add reverse edge ,set capacity to zero,cost to negative
        adj[to].emplace_back(edges.size());
        edges.emplace_back(to, from, 0, -cost);
    }

    bool MinCostMaxFlow::spfa(int source, int sink)
    {
        std::vector<int>dist(total_nodes, MaxFlowGraph::INF);
        std::vector<bool>in_queue(total_nodes, false);
        std::vector<int>flow(total_nodes, MaxFlowGraph::INF);
        std::vector<int>prev(total_nodes, 0);

        std::queue<int>q;
        q.push(source);
        in_queue[source] = true;
        dist[source] = 0;

        while (!q.empty()) {
            int now_at = q.front();
            q.pop();
            in_queue[now_at] = false;

            for (auto eid : adj[now_at]) //traverse all linked edges
            {
                Edge& e = edges[eid];
                if (e.flow<e.capacity && dist[e.to]>dist[now_at] + e.cost) {
                    dist[e.to] = dist[now_at] + e.cost;
                    prev[e.to] = eid;
                    flow[e.to] = std::min(flow[now_at], e.capacity - e.flow);
                    if (!in_queue[e.to]) {
                        q.push(e.to);
                        in_queue[e.to] = true;
                    }
                }
            }
        }

        if (dist[sink] == MaxFlowGraph::INF)
            return false;

        int now_at = sink;
        while (now_at != source) {
            int prev_edge = prev[now_at];
            edges[prev_edge].flow += flow[sink];
            edges[prev_edge ^ 1].flow -= flow[sink];
            now_at = edges[prev_edge].from;
        }

        return true;
    }

    int MinCostMaxFlow::get_distance(int idx_in_left, int idx_in_right)
    {
        if (l_nodes[idx_in_left] == -1) {
            return 0;
        }

        float val = matrix[l_nodes[idx_in_left]][r_nodes[idx_in_right]];
        return std::min(static_cast<int>(val), MaxFlowGraph::MCMF_MAX_EDGE_COST);
    }


    MaxFlowSolver::MaxFlowSolver(const std::vector<int>& u_nodes, const std::vector<int>& v_nodes,
        const std::unordered_map<int, std::vector<int>>& uv_link_limits,
        const std::unordered_map<int, std::vector<int>>& uv_unlink_limits,
        const std::vector<int>& u_capacity,
        const std::vector<int>& v_capacity,
        const std::vector<std::pair<std::set<int>,int>>& v_group_capacity)
    {
        assert(u_capacity.empty() || u_capacity.size() == u_nodes.size());
        assert(v_capacity.empty() || v_capacity.size() == v_nodes.size());
        l_nodes = u_nodes;
        r_nodes = v_nodes;
        total_nodes = u_nodes.size() + v_nodes.size() + v_group_capacity.size() + 2;
        source_id = total_nodes - 2;
        sink_id = total_nodes - 1;

        adj.resize(total_nodes);

        std::vector<int>v_node_to(v_nodes.size(), sink_id);
        for (size_t gid = 0; gid < v_group_capacity.size(); ++gid) {
            for (auto vid : v_group_capacity[gid].first)
                v_node_to[vid] = l_nodes.size() + r_nodes.size() + gid;
        }

        // add edge from source to left nodes
        for (int idx = 0; idx < l_nodes.size(); ++idx) {
            int capacity = u_capacity.empty() ? 1 : u_capacity[idx];
            add_edge(source_id, idx, capacity);
        }
        // add edge from right nodes to v_node_to(sink node or temp group node)
        for (int idx = 0; idx < r_nodes.size(); ++idx) {
            int capacity = v_capacity.empty() ? 1 : v_capacity[idx];
            add_edge(l_nodes.size() + idx, v_node_to[idx], capacity);
        }

        // add edge from temp group node to sink node
        for (int idx = 0; idx < v_group_capacity.size(); ++idx) {
            int capacity = v_group_capacity[idx].second;
            add_edge(l_nodes.size() + r_nodes.size() + idx, sink_id, capacity);
        }

        // add edge from left nodes to right nodes
        for (int i = 0; i < l_nodes.size(); ++i) {
            int from_idx = i;
            // process link limits , i can only link to uv_link_limits
            if (auto iter = uv_link_limits.find(i); iter != uv_link_limits.end()) {
                for (auto r_id : iter->second)
                    add_edge(from_idx, l_nodes.size() + r_id, 1);
                continue;
            }
            // process unlink limits
            std::optional<std::vector<int>> unlink_limits;
            if (auto iter = uv_unlink_limits.find(i); iter != uv_unlink_limits.end())
                unlink_limits = iter->second;

            for (int j = 0; j < r_nodes.size(); ++j) {
                // check whether i can link to j
                if (unlink_limits.has_value() && std::find(unlink_limits->begin(), unlink_limits->end(), j) != unlink_limits->end())
                    continue;
                add_edge(from_idx, l_nodes.size() + j, 1);
            }
        }
    }

    void MaxFlowSolver::add_edge(int from, int to, int capacity)
    {
        adj[from].emplace_back(edges.size());
        edges.emplace_back(from, to, capacity);
        //also add reverse edge ,set capacity to zero
        adj[to].emplace_back(edges.size());
        edges.emplace_back(to, from, 0);
    }

    std::vector<int> MaxFlowSolver::solve() {
        std::vector<int> augment;
        std::vector<int> previous(total_nodes, 0);
        while (1) {
            std::vector<int>(total_nodes, 0).swap(augment);
            std::queue<int> travel;
            travel.push(source_id);
            augment[source_id] = MaxFlowGraph::INF;
            while (!travel.empty()) {
                int from = travel.front();
                travel.pop();

                // traverse all linked edges
                for (int i = 0; i < adj[from].size(); ++i) {
                    int eid = adj[from][i];
                    Edge& tmp = edges[eid];
                    if (augment[tmp.to] == 0 && tmp.capacity > tmp.flow) {
                        previous[tmp.to] = eid;
                        augment[tmp.to] = std::min(augment[from], tmp.capacity - tmp.flow);
                        travel.push(tmp.to);
                    }
                }

                // already find an extend path, stop and do update
                if (augment[sink_id] != 0)
                    break;
            }
            // no longer have extend path
            if (augment[sink_id] == 0)
                break;

            for (int i = sink_id; i != source_id; i = edges[previous[i]].from) {
                edges[previous[i]].flow += augment[sink_id];
                edges[previous[i] ^ 1].flow -= augment[sink_id];
            }
        }

        std::vector<int> matching(l_nodes.size(), MaxFlowGraph::INVALID_ID);
        // to get the match info, just traverse the left nodes and
        // check the edge with flow > 0 and linked to right nodes
        for (int u = 0; u < l_nodes.size(); ++u) {
            for (int eid : adj[u]) {
                Edge& e = edges[eid];
                if (e.flow > 0 && e.to >= l_nodes.size() && e.to < l_nodes.size() + r_nodes.size())
                    matching[e.from] = r_nodes[e.to - l_nodes.size()];
            }
        }
        return matching;
    }

    GeneralMinCostSolver::~GeneralMinCostSolver()
    {
    }

    GeneralMinCostSolver::GeneralMinCostSolver(const std::vector<std::vector<float>>& matrix_, const std::vector<int>& u_nodes, const std::vector<int>& v_nodes)
    {
        m_solver = std::make_unique<MinCostMaxFlow>();
        m_solver->matrix = matrix_;;
        m_solver->l_nodes = u_nodes;
        m_solver->r_nodes = v_nodes;

        m_solver->total_nodes = u_nodes.size() + v_nodes.size() + 2;

        m_solver->source_id =m_solver->total_nodes - 2;
        m_solver->sink_id = m_solver->total_nodes - 1;

        m_solver->adj.resize(m_solver->total_nodes);


        // add edge from source to left nodes,cost to 0
        for (int i = 0; i < m_solver->l_nodes.size(); ++i)
            m_solver->add_edge(m_solver->source_id, i, 1, 0);

        // add edge from right nodes to sink,cost to 0
        for (int i = 0; i < m_solver->r_nodes.size(); ++i)
            m_solver->add_edge(m_solver->l_nodes.size() + i, m_solver->sink_id, 1, 0);

        // add edge from left node to right nodes
        for (int i = 0; i < m_solver->l_nodes.size(); ++i) {
            int from_idx = i;
            for (int j = 0; j < m_solver->r_nodes.size(); ++j) {
                int to_idx = m_solver->l_nodes.size() + j;
                m_solver->add_edge(from_idx, to_idx, 1, m_solver->get_distance(i, j));
            }
        }
    }

    std::vector<int> GeneralMinCostSolver::solve() {
        return m_solver->solve();
    }

// ==================== GeneralMinCostLowerBoundsSolver ====================
    GeneralMinCostLowerBoundsSolver::~GeneralMinCostLowerBoundsSolver() = default;

    GeneralMinCostLowerBoundsSolver::GeneralMinCostLowerBoundsSolver(const std::vector<FlushMatrix>                  &matrix_,
                                                                     const std::vector<int>                          &u_nodes,
                                                                     const std::vector<int>                          &v_nodes,
                                                                     const std::vector<int>                          &v_nodes_group,
                                                                     const std::unordered_map<int, std::vector<int>> &uv_link_limits,
                                                                     const std::unordered_map<int, std::vector<int>> &uv_unlink_limits)
    {
        flush_matrix       = matrix_;
        l_nodes            = u_nodes;
        r_nodes            = v_nodes;
        r_nodes_group      = v_nodes_group;
        m_uv_link_limits   = uv_link_limits;
        m_uv_unlink_limits = uv_unlink_limits;
        num_groups         = *std::max_element(r_nodes_group.begin(), r_nodes_group.end()) + 1;

        m_solver_lower_bounds = std::make_unique<MaxFlowWithLowerBounds>();
        m_solver_min_cost = std::make_unique<MinCostMaxFlow>();
    }

    std::vector<int> GeneralMinCostLowerBoundsSolver::solve()
    {
        // group nodes that do not need a lower-bound constraint
        std::unordered_set<int> no_lower_group;
        for (int i = 0; i < r_nodes.size(); i++) {
            if (r_nodes[i] >= 0)
                no_lower_group.insert(r_nodes_group[i]);
        }

        // 1. build the lower-bound network graph
        build_feasible_graph(no_lower_group);

        // 2. compute the max flow
        int need = 0;
        for (int d : demand)
            if (d > 0) need += d;
        std::vector<int> feasible_matching;
        int pushed_flow = m_solver_lower_bounds->solve(feasible_matching);
        assert(need == pushed_flow);

        // 3. convert the lower-bound max-flow network into a min-cost-max-flow network
        build_graph_with_feasible_result();
        // 4. compute the min-cost max-flow
        auto min_cost_matching = m_solver_min_cost->solve();

        return min_cost_matching;
    }

    void GeneralMinCostLowerBoundsSolver::build_feasible_graph(const std::unordered_set<int> &no_lower_groups)
    {
        m_solver_lower_bounds->l_nodes = l_nodes;
        m_solver_lower_bounds->r_nodes = r_nodes;
        m_solver_lower_bounds->total_nodes = l_nodes.size() + r_nodes.size() + num_groups + 2;

        m_solver_lower_bounds->source_id = m_solver_lower_bounds->total_nodes - 2;
        m_solver_lower_bounds->sink_id   = m_solver_lower_bounds->total_nodes - 1;
        m_solver_lower_bounds->adj.resize(m_solver_lower_bounds->total_nodes);
        demand.resize(m_solver_lower_bounds->total_nodes, 0);

        const int L = m_solver_lower_bounds->l_nodes.size();
        const int R = m_solver_lower_bounds->r_nodes.size();

        // source -> l
        for (int i = 0; i < L; ++i)
            m_solver_lower_bounds->add_edge(m_solver_lower_bounds->source_id, i, 1);

        // u -> v (with link/unlink limits)
        for (int i = 0; i < L; ++i) {
            if (auto it = m_uv_link_limits.find(i); it != m_uv_link_limits.end()) {
                for (int j : it->second)
                    m_solver_lower_bounds->add_edge(i, L + j, 1);
                continue;
            }

            std::optional<std::vector<int>> unlink_limits;
            if (auto it = m_uv_unlink_limits.find(i); it != m_uv_unlink_limits.end())
                unlink_limits = it->second;

            for (int j = 0; j < R; ++j) {
                if (unlink_limits.has_value() && std::find(unlink_limits->begin(), unlink_limits->end(), j) != unlink_limits->end())
                    continue;
                m_solver_lower_bounds->add_edge(i, L + j, 1);
            }
        }

        // r -> group
        for (int j = 0; j < R; ++j) {
            int g = r_nodes_group[j];
            m_solver_lower_bounds->add_edge(L + j, L + R + g, 1);
        }

        // group -> sink (lower bound = 1)
        for (int g = 0; g < num_groups; ++g) {
            if (no_lower_groups.count(g))
                m_solver_lower_bounds->add_edge(L + R + g, m_solver_lower_bounds->sink_id, R);
            else
                add_edge_with_lower_bound(L + R + g, m_solver_lower_bounds->sink_id, 1, R, 0);
        }

        max_flow_edges = m_solver_lower_bounds->edges.size();

        // support lower bounds, add super source  super sink
        super_source = m_solver_lower_bounds->total_nodes++;
        super_sink = m_solver_lower_bounds->total_nodes++;

        m_solver_lower_bounds->adj.resize(m_solver_lower_bounds->total_nodes);
        demand.resize(m_solver_lower_bounds->total_nodes, 0);

        for (int i = 0; i < super_source; ++i) {
            if (demand[i] > 0) {
                m_solver_lower_bounds->add_edge(super_source, i, demand[i]);
            } else if (demand[i] < 0) {
                m_solver_lower_bounds->add_edge(i, super_sink, -demand[i]);
            }
        }
        m_solver_lower_bounds->add_edge(m_solver_lower_bounds->sink_id, m_solver_lower_bounds->source_id, MaxFlowGraph::INF);
        source_id = m_solver_lower_bounds->source_id;
        sink_id = m_solver_lower_bounds->sink_id;
        m_solver_lower_bounds->source_id = super_source;
        m_solver_lower_bounds->sink_id = super_sink;
    }

    void GeneralMinCostLowerBoundsSolver::build_graph_with_feasible_result()
    {
        for (auto&lb:lower_bound_edges){
            m_solver_lower_bounds->edges[lb.edge_id].flow += lb.lower;
            m_solver_lower_bounds->edges[lb.edge_id ^ 1].flow -= lb.lower;
        }

        m_solver_min_cost->l_nodes = m_solver_lower_bounds->l_nodes;
        m_solver_min_cost->r_nodes = m_solver_lower_bounds->r_nodes;

        m_solver_min_cost->source_id = source_id;
        m_solver_min_cost->sink_id = sink_id;
        m_solver_min_cost->total_nodes = sink_id + 1;

        m_solver_min_cost->edges = m_solver_lower_bounds->edges;
        m_solver_min_cost->edges.erase(m_solver_min_cost->edges.begin() + max_flow_edges, m_solver_min_cost->edges.end());

        m_solver_min_cost->adj = m_solver_lower_bounds->adj;
        m_solver_min_cost->adj.resize(m_solver_min_cost->total_nodes);
        for (auto &node_edges : m_solver_min_cost->adj) {
            node_edges.erase(std::remove_if(node_edges.begin(), node_edges.end(), [this](int val) {return val >= this->max_flow_edges;}), node_edges.end());
        }


        for (auto& e : m_solver_min_cost->edges) {
            int L            = m_solver_min_cost->l_nodes.size();
            int R            = m_solver_min_cost->r_nodes.size();

            if (e.from < L && e.to >= L && e.to < L + R) {
                int idx_in_left  = e.from;
                int idx_in_right = e.to - L;
                int group_id = r_nodes_group[idx_in_right];

                if (r_nodes[idx_in_right] == -1) continue;
                e.cost = flush_matrix[group_id][l_nodes[idx_in_left]][r_nodes[idx_in_right]];
            }
        }
    }
    void GeneralMinCostLowerBoundsSolver::add_edge_with_lower_bound(int from, int to, int lower, int upper, int cost)
    {
        int eid = m_solver_lower_bounds->edges.size();
        m_solver_lower_bounds->add_edge(from, to, upper - lower);

        lower_bound_edges.push_back({eid, lower});
        demand[from] -= lower;
        demand[to]   += lower;
    }

// ==================== GroupMinCostFlowSolver ====================
    GroupMinCostFlowSolver::~GroupMinCostFlowSolver() = default;

    GroupMinCostFlowSolver::GroupMinCostFlowSolver(const std::vector<FlushMatrix>                  &matrix_,
                                                   const std::vector<int>                          &u_nodes,
                                                   const std::vector<int>                          &v_nodes,
                                                   const std::vector<int>                          &v_nodes_group,
                                                   const std::unordered_map<int, std::vector<int>> &uv_link_limits,
                                                   const std::unordered_map<int, std::vector<int>> &uv_unlink_limits)
    {
        flush_matrix       = matrix_;
        l_nodes            = u_nodes;
        r_nodes            = v_nodes;
        r_nodes_group      = v_nodes_group;
        m_uv_link_limits   = uv_link_limits;
        m_uv_unlink_limits = uv_unlink_limits;
        num_groups         = *std::max_element(r_nodes_group.begin(), r_nodes_group.end()) + 1;

        m_solver = std::make_unique<MinCostMaxFlow>();
        build_graph();
    }

    int GroupMinCostFlowSolver::get_flush_cost(int l_idx, int r_idx)
    {
        if (r_nodes[r_idx] == -1)
            return 0;
        int group_id = r_nodes_group[r_idx];
        return (int)flush_matrix[group_id][l_nodes[l_idx]][r_nodes[r_idx]];
    }

    void GroupMinCostFlowSolver::build_graph()
    {
        const int L = (int)l_nodes.size();
        const int R = (int)r_nodes.size();
        const int G = num_groups;

        m_solver->l_nodes    = l_nodes;
        m_solver->r_nodes    = r_nodes;
        m_solver->total_nodes = L + R + G + 2;
        m_solver->source_id  = L + R + G;
        m_solver->sink_id    = L + R + G + 1;
        m_solver->adj.resize(m_solver->total_nodes);

        int max_flush = 0;
        for (const auto &mat : flush_matrix)
            for (const auto &row : mat)
                for (float v : row)
                    max_flush = std::max(max_flush, (int)v);
        int bonus = max_flush * L + 1;

        // source -> l_i
        for (int i = 0; i < L; ++i)
            m_solver->add_edge(m_solver->source_id, i, 1, 0);

        // l_i -> r_j (with link/unlink limits)
        for (int i = 0; i < L; ++i) {
            if (auto it = m_uv_link_limits.find(i); it != m_uv_link_limits.end()) {
                for (int j : it->second)
                    m_solver->add_edge(i, L + j, 1, get_flush_cost(i, j));
                continue;
            }

            std::optional<std::vector<int>> unlink_limits;
            if (auto it = m_uv_unlink_limits.find(i); it != m_uv_unlink_limits.end())
                unlink_limits = it->second;

            for (int j = 0; j < R; ++j) {
                if (unlink_limits.has_value() && std::find(unlink_limits->begin(), unlink_limits->end(), j) != unlink_limits->end())
                    continue;
                m_solver->add_edge(i, L + j, 1, get_flush_cost(i, j));
            }
        }

        // r_j -> group_g
        // Compute per-nozzle incoming edge count as capacity upper bound.
        // When unlink_limits restrict multiple filaments to the same nozzle,
        // capacity=1 would block valid assignments. Using the actual in-degree
        // allows the necessary flow while still preserving nozzle-level balance
        // (a nozzle with fewer forced filaments keeps a tighter cap).
        // The first unit carries a small nozzle-bonus to encourage spreading
        // filaments across distinct nozzles within the same group.
        int nozzle_bonus = max_flush + 1;
        std::vector<int> r_in_degree(R, 0);
        for (int i = 0; i < L; ++i) {
            if (auto it = m_uv_link_limits.find(i); it != m_uv_link_limits.end()) {
                for (int j : it->second)
                    r_in_degree[j]++;
                continue;
            }
            std::optional<std::vector<int>> unlink_limits;
            if (auto it = m_uv_unlink_limits.find(i); it != m_uv_unlink_limits.end())
                unlink_limits = it->second;
            for (int j = 0; j < R; ++j) {
                if (unlink_limits.has_value() && std::find(unlink_limits->begin(), unlink_limits->end(), j) != unlink_limits->end())
                    continue;
                r_in_degree[j]++;
            }
        }

        for (int j = 0; j < R; ++j) {
            int g = r_nodes_group[j];
            int cap = std::max(r_in_degree[j], 1);
            // First unit gets -nozzle_bonus to prefer using distinct nozzles
            m_solver->add_edge(L + j, L + R + g, 1, -nozzle_bonus);
            if (cap > 1)
                m_solver->add_edge(L + j, L + R + g, cap - 1, 0);
        }

        // group_g -> sink (split: first unit gets -bonus, rest gets 0)
        // bonus >> nozzle_bonus, so group coverage always takes priority
        for (int g = 0; g < G; ++g) {
            m_solver->add_edge(L + R + g, m_solver->sink_id, 1, -bonus);
            if (L > 1)
                m_solver->add_edge(L + R + g, m_solver->sink_id, L - 1, 0);
        }
    }

    std::vector<int> GroupMinCostFlowSolver::solve()
    {
        return m_solver->solve();
    }

// ==================== MinFlushFlowSolver ====================
    MinFlushFlowSolver::~MinFlushFlowSolver()
    {
    }

    MinFlushFlowSolver::MinFlushFlowSolver(const std::vector<std::vector<float>>& matrix_, const std::vector<int>& u_nodes, const std::vector<int>& v_nodes,
        const std::unordered_map<int, std::vector<int>>& uv_link_limits,
        const std::unordered_map<int, std::vector<int>>& uv_unlink_limits,
        const std::vector<int>& u_capacity,
        const std::vector<int>& v_capacity,
        const std::vector<std::pair<std::set<int>,int>>&v_group_capacity)
    {
        assert(u_capacity.empty() || u_capacity.size() == u_nodes.size());
        assert(v_capacity.empty() || v_capacity.size() == v_nodes.size());
        m_solver = std::make_unique<MinCostMaxFlow>();
        m_solver->matrix = matrix_;;
        m_solver->l_nodes = u_nodes;
        m_solver->r_nodes = v_nodes;

        m_solver->total_nodes = u_nodes.size() + v_nodes.size() + v_group_capacity.size() + 2;

        m_solver->source_id =m_solver->total_nodes - 2;
        m_solver->sink_id = m_solver->total_nodes - 1;

        m_solver->adj.resize(m_solver->total_nodes);

        std::vector<int> v_node_to(v_nodes.size(), m_solver->sink_id);
        for (size_t gid = 0; gid < v_group_capacity.size(); ++gid) {
            for (auto vid : v_group_capacity[gid].first)
                v_node_to[vid] = m_solver->l_nodes.size() + m_solver->r_nodes.size() + gid;
        }

        // add edge from source to left nodes,cost to 0
        for (int i = 0; i < m_solver->l_nodes.size(); ++i) {
            int capacity = u_capacity.empty() ? 1 : u_capacity[i];
            m_solver->add_edge(m_solver->source_id, i, capacity, 0);
        }
        // add edge from right nodes to sink,cost to 0
        for (int i = 0; i < m_solver->r_nodes.size(); ++i) {
            int capacity = v_capacity.empty() ? 1 : v_capacity[i];
            m_solver->add_edge(m_solver->l_nodes.size() + i, v_node_to[i], capacity, 0);
        }
        // add edge from temp group node to sink node
        for(int i=0;i<v_group_capacity.size();++i){
            int capacity = v_group_capacity[i].second;
            m_solver->add_edge(m_solver->l_nodes.size() + m_solver->r_nodes.size() + i, m_solver->sink_id, capacity, 0);
        }
        // add edge from left node to right nodes
        for (int i = 0; i < m_solver->l_nodes.size(); ++i) {
            int from_idx = i;
            // process link limits, i can only link to link_limits
            if (auto iter = uv_link_limits.find(i); iter != uv_link_limits.end()) {
                for (auto r_id : iter->second)
                    m_solver->add_edge(from_idx, m_solver->l_nodes.size() + r_id, 1, m_solver->get_distance(i, r_id));
                continue;
            }

            // process unlink limits, check whether i can link to j
            std::optional<std::vector<int>> unlink_limits;
            if (auto iter = uv_unlink_limits.find(i); iter != uv_unlink_limits.end())
                unlink_limits = iter->second;
            for (int j = 0; j < m_solver->r_nodes.size(); ++j) {
                if (unlink_limits.has_value() && std::find(unlink_limits->begin(), unlink_limits->end(), j) != unlink_limits->end())
                    continue;
                m_solver->add_edge(from_idx, m_solver->l_nodes.size() + j, 1, m_solver->get_distance(i, j));
            }
        }
    }

    std::vector<int> MinFlushFlowSolver::solve() {
        return m_solver->solve();
    }

    MatchModeGroupSolver::~MatchModeGroupSolver()
    {
    }

    MatchModeGroupSolver::MatchModeGroupSolver(const std::vector<std::vector<float>>& matrix_, const std::vector<int>& u_nodes, const std::vector<int>& v_nodes, const std::vector<int>& v_capacity, const std::unordered_map<int, std::vector<int>>& uv_unlink_limits)
    {
        assert(v_nodes.size() == v_capacity.size());
        m_solver = std::make_unique<MinCostMaxFlow>();
        m_solver->matrix = matrix_;;
        m_solver->l_nodes = u_nodes;
        m_solver->r_nodes = v_nodes;

        m_solver->total_nodes = u_nodes.size() + v_nodes.size() + 2;

        m_solver->source_id = m_solver->total_nodes - 2;
        m_solver->sink_id = m_solver->total_nodes - 1;

        m_solver->adj.resize(m_solver->total_nodes);


        // add edge from source to left nodes,cost to 0
        for (int i = 0; i < m_solver->l_nodes.size(); ++i)
            m_solver->add_edge(m_solver->source_id, i, 1, 0);

        // add edge from right nodes to sink,cost to 0
        for (int i = 0; i < m_solver->r_nodes.size(); ++i)
            m_solver->add_edge(m_solver->l_nodes.size() + i, m_solver->sink_id, v_capacity[i], 0);

        // add edge from left node to right nodes
        for (int i = 0; i < m_solver->l_nodes.size(); ++i) {
            int from_idx = i;

            // process unlink limits, check whether i can link to j
            std::optional<std::vector<int>> unlink_limits;
            if (auto iter = uv_unlink_limits.find(i); iter != uv_unlink_limits.end())
                unlink_limits = iter->second;
            for (int j = 0; j < m_solver->r_nodes.size(); ++j) {
                if (unlink_limits.has_value() && std::find(unlink_limits->begin(), unlink_limits->end(), j) != unlink_limits->end())
                    continue;
                m_solver->add_edge(from_idx, m_solver->l_nodes.size() + j, 1, m_solver->get_distance(i, j));
            }
        }
    }

    std::vector<int> MatchModeGroupSolver::solve() {
        return m_solver->solve();
    }

    //solve the problem by searching the least flush of current filament
    static std::vector<unsigned int> solve_extruder_order_with_greedy(const std::vector<std::vector<float>>& wipe_volumes,
        const std::vector<unsigned int> curr_layer_extruders,
        const std::optional<unsigned int>& start_extruder_id,
        float* min_cost)
    {
        float cost = 0;
        std::vector<unsigned int> best_seq;
        std::vector<bool>is_visited(curr_layer_extruders.size(), false);
        std::optional<unsigned int>prev_filament = start_extruder_id;
        int idx = curr_layer_extruders.size();
        while (idx > 0) {
            if (!prev_filament) {
                auto iter = std::find_if(is_visited.begin(), is_visited.end(), [](auto item) {return item == 0; });
                assert(iter != is_visited.end());
                prev_filament = curr_layer_extruders[iter - is_visited.begin()];
            }
            int target_idx = -1;
            int target_cost = std::numeric_limits<int>::max();
            for (size_t k = 0; k < is_visited.size(); ++k) {
                if (!is_visited[k]) {
                    if (wipe_volumes[*prev_filament][curr_layer_extruders[k]] < target_cost ||
                        (wipe_volumes[*prev_filament][curr_layer_extruders[k]] == target_cost && prev_filament == curr_layer_extruders[k])) {
                        target_idx = k;
                        target_cost = wipe_volumes[*prev_filament][curr_layer_extruders[k]];
                    }
                }
            }
            assert(target_idx != -1);
            cost += target_cost;
            best_seq.emplace_back(curr_layer_extruders[target_idx]);
            prev_filament = curr_layer_extruders[target_idx];
            is_visited[target_idx] = true;
            idx -= 1;
        }
        if (min_cost)
            *min_cost = cost;
        return best_seq;
    }

    //solve the problem by forcasting one layer
    static std::vector<unsigned int> solve_extruder_order_with_forcast(const std::vector<std::vector<float>>& wipe_volumes,
        std::vector<unsigned int> curr_layer_extruders,
        std::vector<unsigned int> next_layer_extruders,
        const std::optional<unsigned int>& start_extruder_id,
        float* min_cost)
    {
        std::sort(curr_layer_extruders.begin(), curr_layer_extruders.end());
        std::sort(next_layer_extruders.begin(), next_layer_extruders.end());
        float best_cost = std::numeric_limits<float>::max();
        int best_change = std::numeric_limits<int>::max(); // add filament change check in case flush volume between different filament is 0
        std::vector<unsigned int>best_seq;

        auto get_filament_change_count = [](const std::vector<unsigned int>& curr_seq, const std::vector<unsigned int>& next_seq,const std::optional<unsigned int>& start_extruder_id) {
            int count = 0;
            auto prev_extruder_id = start_extruder_id;
            for (auto seq : { curr_seq,next_seq }) {
                for (auto eid : seq) {
                    if (prev_extruder_id && prev_extruder_id != eid) {
                        count += 1;
                    }
                    prev_extruder_id = eid;
                }
            }
            return count;

            };

        do {
            std::optional<unsigned int>prev_extruder_1 = start_extruder_id;
            float curr_layer_cost = 0;
            for (size_t idx = 0; idx < curr_layer_extruders.size(); ++idx) {
                if (prev_extruder_1)
                    curr_layer_cost += wipe_volumes[*prev_extruder_1][curr_layer_extruders[idx]];
                prev_extruder_1 = curr_layer_extruders[idx];
            }
            if (curr_layer_cost > best_cost)
                continue;
            do {
                std::optional<unsigned int>prev_extruder_2 = prev_extruder_1;
                float total_cost = curr_layer_cost;
                int total_change = get_filament_change_count(curr_layer_extruders, next_layer_extruders, start_extruder_id);

                for (size_t idx = 0; idx < next_layer_extruders.size(); ++idx) {
                    if (prev_extruder_2)
                        total_cost += wipe_volumes[*prev_extruder_2][next_layer_extruders[idx]];
                    prev_extruder_2 = next_layer_extruders[idx];
                }

                if (total_cost < best_cost || (total_cost == best_cost && total_change < best_change)) {
                    best_cost = total_cost;
                    best_seq = curr_layer_extruders;
                    best_change = total_change;
                }
            } while (std::next_permutation(next_layer_extruders.begin(), next_layer_extruders.end()));
        } while (std::next_permutation(curr_layer_extruders.begin(), curr_layer_extruders.end()));

        if (min_cost) {
            float real_cost = 0;
            std::optional<unsigned int>prev_extruder = start_extruder_id;
            for (size_t idx = 0; idx < best_seq.size(); ++idx) {
                if (prev_extruder)
                    real_cost += wipe_volumes[*prev_extruder][best_seq[idx]];
                prev_extruder = best_seq[idx];
            }
            *min_cost = real_cost;
        }
        return best_seq;
    }

    // Shortest hamilton path problem
    static std::vector<unsigned int> solve_extruder_order(const std::vector<std::vector<float>>& wipe_volumes,
        std::vector<unsigned int> all_extruders,
        std::optional<unsigned int> start_extruder_id,
        float* min_cost)
    {
        bool add_start_extruder_flag = false;

        if (start_extruder_id) {
            auto start_iter = std::find(all_extruders.begin(), all_extruders.end(), start_extruder_id);
            if (start_iter == all_extruders.end())
                all_extruders.insert(all_extruders.begin(), *start_extruder_id), add_start_extruder_flag = true;
            else
                std::swap(*all_extruders.begin(), *start_iter);
        }
        else {
            start_extruder_id = all_extruders.front();
        }

        unsigned int iterations = (1 << all_extruders.size());
        unsigned int final_state = iterations - 1;
        // One block of memory for all states, and the volumes by position, so that the loops below only read arrays. Every
        // state holds the start filament, bit 0, so only the odd states have a row. A row is padded to whole blocks.
        using Block = Eigen::Array<float, 4, 1>;
        constexpr size_t block_size = 4;
        const size_t n   = all_extruders.size();
        const size_t row = (n + block_size - 1) / block_size * block_size;
        std::vector<float> cache(iterations / 2 * row, std::numeric_limits<float>::max());
        auto costs_of = [&cache, row](unsigned int state) { return cache.data() + (state >> 1) * row; };
        std::vector<float> volume_to(n * row, 0.f); // [target * row + mid_point]
        for (size_t target = 0; target < n; ++target)
            for (size_t mid_point = 0; mid_point < n; ++mid_point)
                volume_to[target * row + mid_point] = wipe_volumes[all_extruders[mid_point]][all_extruders[target]];
        costs_of(1)[0] = 0.f; // only the start filament has been used
        for (unsigned int state = 3; state < iterations; state += 2) {
            float* costs = costs_of(state);
            for (unsigned int target = 1; target < n; ++target) {
                if (!(state >> target & 1))
                    continue;
                // A filament that the state before does not hold has the largest cost there, which no volume lowers.
                const float* from_cost = costs_of(state - (1u << target));
                const float* volume    = volume_to.data() + target * row;
                Block        best      = Eigen::Map<const Block>(from_cost) + Eigen::Map<const Block>(volume);
                for (size_t i = block_size; i < row; i += block_size)
                    best = best.min(Eigen::Map<const Block>(from_cost + i) + Eigen::Map<const Block>(volume + i));
                costs[target] = best.minCoeff();
            }
        }

        //get res
        float cost = std::numeric_limits<float>::max();
        int final_dst = 0;
        for (unsigned int dst = 0; dst < all_extruders.size(); ++dst) {
            if (all_extruders[dst] != start_extruder_id && cost > costs_of(final_state)[dst]) {
                cost = costs_of(final_state)[dst];
                if (min_cost)
                    *min_cost = cost;
                final_dst = dst;
            }
        }

        std::vector<unsigned int>path;
        unsigned int curr_state = final_state;
        int curr_point = final_dst;
        while (curr_point != -1) {
            path.emplace_back(all_extruders[curr_point]);
            const float reached = costs_of(curr_state)[curr_point];
            curr_state -= (1 << curr_point);
            // The first filament that leads to the cost was the one before. The start has none.
            int mid_point = -1;
            if (curr_point != 0)
                for (size_t i = 0; i < n && mid_point < 0; ++i)
                    if ((curr_state >> i & 1) && costs_of(curr_state)[i] + volume_to[curr_point * row + i] == reached)
                        mid_point = int(i);
            curr_point = mid_point;
        };

        if (add_start_extruder_flag)
            path.pop_back();

        std::reverse(path.begin(), path.end());
        return path;
    }



    template<class T>
    static std::vector<T> collect_filaments_in_groups(const std::unordered_set<unsigned int>& group, const std::vector<unsigned int>& filament_list) {
        std::vector<T>ret;
        ret.reserve(group.size());
        for (auto& f : filament_list) {
            if (auto iter = group.find(f); iter != group.end())
                ret.emplace_back(static_cast<T>(f));
        }
        return ret;
    }

    // get best filament order of single nozzle
    std::vector<unsigned int> get_extruders_order(const std::vector<std::vector<float>>& wipe_volumes,
        const std::vector<unsigned int>& curr_layer_extruders,
        const std::vector<unsigned int>& next_layer_extruders,
        const std::optional<unsigned int>& start_extruder_id,
        bool use_forcast,
        float* cost)
    {
        if (curr_layer_extruders.empty()) {
            if (cost)
                *cost = 0;
            return curr_layer_extruders;
        }
        if (curr_layer_extruders.size() == 1) {
            if (cost) {
                *cost = 0;
                if (start_extruder_id)
                    *cost = wipe_volumes[*start_extruder_id][curr_layer_extruders[0]];
            }
            return curr_layer_extruders;
        }

        if (use_forcast)
            return solve_extruder_order_with_forcast(wipe_volumes, curr_layer_extruders, next_layer_extruders, start_extruder_id, cost);
        else if (curr_layer_extruders.size() <= 20)
            return solve_extruder_order(wipe_volumes, curr_layer_extruders, start_extruder_id, cost);
        else
            return solve_extruder_order_with_greedy(wipe_volumes, curr_layer_extruders, start_extruder_id, cost);
    }


    // The filaments of the first layer that a nozzle prints, which are those it could begin with while it holds none.
    // Empty when there is no choice, because it is a single one or the sequence of the layer is set.
    static std::vector<unsigned int> possible_first_filaments(const std::unordered_set<unsigned int>& filaments_of_nozzle,
        const std::vector<std::vector<unsigned int>>& layer_filaments,
        const std::map<size_t, std::vector<unsigned int>>& set_sequences)
    {
        for (size_t layer = 0; layer < layer_filaments.size(); ++layer) {
            auto filaments = collect_filaments_in_groups<unsigned int>(filaments_of_nozzle, layer_filaments[layer]);
            if (!filaments.empty())
                return filaments.size() == 1 || set_sequences.count(layer) ? std::vector<unsigned int>() : filaments;
        }
        return {};
    }

    // Single-nozzle flush-minimizing reorder over one filament set / one flush matrix, with an
    // optional seed filament. Extracted from the group loop so the multi-nozzle reorder can call it
    // per physical nozzle.
    // TODO: add custom sequence
    static int reorder_filaments_for_minimum_flush_volume_base(const std::vector<unsigned int>& filament_lists,
        const std::vector<std::vector<unsigned int>>& layer_filaments,
        const FlushMatrix& flush_matrix,
        const std::function<bool(int, std::vector<int>&)>& get_custom_seq,
        LayerSequences* filament_sequences,
        std::optional<unsigned int> initial_filament_id = std::nullopt)
    {
        std::map<size_t, std::vector<unsigned int>> custom_layer_sequence_map;
        // The order and cost of the filaments of a layer, after the filament used before them.
        std::map<std::pair<std::optional<unsigned int>, std::vector<unsigned int>>, std::pair<float, std::vector<unsigned int>>> caches;
        std::optional<unsigned int>      curr_filament_id;
        // use the provided initial filament id as the starting state when it is valid
        if (initial_filament_id.has_value() && *initial_filament_id < flush_matrix.size()) {
            curr_filament_id = initial_filament_id;
        }

        for (size_t layer = 0; layer < layer_filaments.size(); ++layer){
            const auto& curr_lf = layer_filaments[layer];
            std::vector<int> custom_filament_seq;
            if (get_custom_seq && get_custom_seq(layer, custom_filament_seq) && !custom_filament_seq.empty()) {
                std::vector<unsigned int> unsign_custom_extruder_seq;
                for (int extruder : custom_filament_seq) {
                    unsigned int unsign_extruder = static_cast<unsigned int>(extruder) - 1;
                    auto it = std::find(layer_filaments[layer].begin(), layer_filaments[layer].end(), unsign_extruder);
                    if (it != layer_filaments[layer].end())
                        unsign_custom_extruder_seq.emplace_back(unsign_extruder);
                }
                assert(layer_filaments[layer].size() == unsign_custom_extruder_seq.size());

                custom_layer_sequence_map[layer] = unsign_custom_extruder_seq;
            }
        }

        std::vector<unsigned int> filament_used;
        std::pair<std::optional<unsigned int>, std::vector<unsigned int>> cache_key;
        // The order of all layers after a loaded filament, or after none.
        auto order_after = [&](std::optional<unsigned int> curr_filament_id, LayerSequences* sequences) {
            if (sequences) {
                sequences->filaments.clear();
                sequences->layer_ends.clear();
                sequences->layer_ends.reserve(layer_filaments.size());
            }
            int cost = 0;
            for (size_t layer = 0; layer < layer_filaments.size(); ++layer) {
                const auto& curr_lf = layer_filaments[layer];

                if(auto iter = custom_layer_sequence_map.find(layer); iter != custom_layer_sequence_map.end()){
                    auto sequence_in_group = collect_filaments_in_groups<unsigned int>(std::unordered_set<unsigned int>(filament_lists.begin(),filament_lists.end()), iter->second);

                    std::optional<unsigned int> prev = curr_filament_id;
                    for (auto& f: sequence_in_group){
                        if(prev)
                            cost += flush_matrix[*prev][f];
                        prev = f;
                    }

                    if(!sequence_in_group.empty()){
                        curr_filament_id = sequence_in_group.back();
                    }

                    if(sequences) {
                        sequences->filaments.insert(sequences->filaments.end(), sequence_in_group.begin(), sequence_in_group.end());
                        sequences->end_layer();
                    }

                    continue;
                }

                filament_used.clear();
                for (unsigned int filament : curr_lf)
                    if (std::find(filament_lists.begin(), filament_lists.end(), filament) != filament_lists.end())
                        filament_used.push_back(filament);
                if (filament_used.empty()) {
                    if (sequences)
                        sequences->end_layer();
                    continue;
                }

                // Enable inter-layer forecast: when choosing filament ordering for current layer,
                // also consider next layer's filament set to minimize inter-layer transition flush.
                // solve_extruder_order_with_forcast() tries all permutations of curr+next layer
                // and picks the ordering that minimizes total flush across both layers.
                // This avoids expensive inter-layer transitions (e.g. ending layer with F2 when
                // next layer starts with F3, costing flush[F2→F3], instead of ending with F3
                // which gives flush[F3→F3]=0). Limited to ≤5 filaments due to O(N!×M!) complexity.
                // The per-nozzle base reorder does not use the inter-layer forecast. This function drives
                // BBL multi-extruder grouping cost and H2C ordering, so keeping it false avoids perturbing
                // existing H2D/H2C output.
                constexpr bool use_forcast = false;
                // A layer with the same filaments in another sequence takes the order found for the first one.
                cache_key.first  = curr_filament_id;
                cache_key.second = filament_used;
                if (!std::is_sorted(cache_key.second.begin(), cache_key.second.end()))
                    std::sort(cache_key.second.begin(), cache_key.second.end());
                auto known = caches.find(cache_key);
                if (known == caches.end()) {
                    float tmp_cost = 0;
                    auto  sequence = get_extruders_order(flush_matrix, filament_used, {}, curr_filament_id, use_forcast, &tmp_cost);
                    known          = caches.emplace(cache_key, std::make_pair(tmp_cost, std::move(sequence))).first;
                }
                const auto& [layer_cost, sequence] = known->second;

                if (sequences) {
                    sequences->filaments.insert(sequences->filaments.end(), sequence.begin(), sequence.end());
                    sequences->end_layer();
                }

                if (!sequence.empty())
                    curr_filament_id = sequence.back();

                cost += layer_cost;
            }
            return cost;
        };

        int cost = order_after(curr_filament_id, filament_sequences);
        if (curr_filament_id)
            return cost;
        // Nothing is loaded. The listed filament stays the first one, unless the whole print purges less after another.
        LayerSequences sequences;
        for (unsigned int first : possible_first_filaments(std::unordered_set<unsigned int>(filament_lists.begin(), filament_lists.end()), layer_filaments, custom_layer_sequence_map))
            if (const int first_cost = order_after(first, filament_sequences ? &sequences : nullptr); first_cost < cost) {
                cost = first_cost;
                if (filament_sequences)
                    std::swap(*filament_sequences, sequences);
            }
        return cost;
    }

    int reorder_filaments_for_minimum_flush_volume(const std::vector<unsigned int>& filament_lists,
        const std::vector<int>& filament_maps,
        const std::vector<std::vector<unsigned int>>& layer_filaments,
        const std::vector<FlushMatrix>& flush_matrix,
        std::optional<std::function<bool(int, std::vector<int>&)>> get_custom_seq,
        std::vector<std::vector<unsigned int>>* filament_sequences,
        const std::unordered_map<int, int>& nozzle_status)
    {
        //only when layer filament num <= 5,we do forcast
        constexpr int max_n_with_forcast = 5;
        int cost = 0;
        // One group per extruder, at least two; a filament mapped past the groups is left out.
        const size_t group_count = std::max<size_t>(flush_matrix.size(), 2);
        std::vector<std::unordered_set<unsigned int>>groups(group_count); //save the grouped filaments
        std::vector<std::vector<std::vector<unsigned int>>> layer_sequences(group_count); //save the reordered filament sequence by group
        std::map<size_t, std::vector<unsigned int>> custom_layer_sequence_map; // save the filament sequences of custom layer

        // group the filament
        for (int i = 0; i < filament_maps.size(); ++i) {
            if (filament_maps[i] >= 0 && filament_maps[i] < (int)group_count)
                groups[filament_maps[i]].insert(filament_lists[i]);
        }
        // The group holding a filament; a filament in no group counts as the last group's.
        auto group_of = [&groups](unsigned int filament) {
            for (size_t idx = 0; idx + 1 < groups.size(); ++idx)
                if (groups[idx].count(filament))
                    return (int)idx;
            return (int)groups.size() - 1;
        };

        // store custom layer sequence
        for (size_t layer = 0; layer < layer_filaments.size(); ++layer) {
            const auto& curr_lf = layer_filaments[layer];

            std::vector<int>custom_filament_seq;
            if (get_custom_seq && (*get_custom_seq)(layer, custom_filament_seq) && !custom_filament_seq.empty()) {
                std::vector<unsigned int> unsign_custom_extruder_seq;
                for (int extruder : custom_filament_seq) {
                    unsigned int unsign_extruder = static_cast<unsigned int>(extruder) - 1;
                    auto it = std::find(curr_lf.begin(), curr_lf.end(), unsign_extruder);
                    if (it != curr_lf.end())
                        unsign_custom_extruder_seq.emplace_back(unsign_extruder);
                }
                assert(curr_lf.size() == unsign_custom_extruder_seq.size());

                custom_layer_sequence_map[layer] = unsign_custom_extruder_seq;
            }
        }
        using uint128_t = boost::multiprecision::uint128_t;
        auto extruders_to_hash_key = [](const std::vector<unsigned int>& curr_layer_extruders,
           const std::vector<unsigned int>& next_layer_extruders,
           const std::optional<unsigned int>& prev_extruder,
           bool use_forcast)->uint128_t
           {
               uint128_t hash_key = 0;
               //31-0 bit define current layer extruder,63-32 bit define next layer extruder,95~64 define prev extruder
               if (prev_extruder)
                   hash_key |= (uint128_t(1) << (64 + *prev_extruder));

               if (use_forcast) {
                   for (auto item : next_layer_extruders)
                       hash_key |= (uint128_t(1) << (32 + item));
               }

               for (auto item : curr_layer_extruders)
                   hash_key |= (uint128_t(1) << item);
               return hash_key;
           };


        // get best layer sequence by group
        // A group only depends on its own filaments. The costs are added below in the order of the groups and layers,
        // because the total is rounded to an integer after each of them.
        std::vector<std::vector<float>> group_costs(groups.size());
        tbb::parallel_for(size_t(0), groups.size(), [&](size_t idx) {
            // case with one group
            if (groups[idx].empty())
                return;
            std::optional<unsigned int>current_extruder_id;
            // seed the group (nozzle) with the filament already loaded, if nozzle_status supplies one
            if (auto it = nozzle_status.find(static_cast<int>(idx)); it != nozzle_status.end() && it->second >= 0) {
                unsigned int initial_fil = static_cast<unsigned int>(it->second);
                if (initial_fil < flush_matrix[idx].size())
                    current_extruder_id = initial_fil;
            }

            std::unordered_map<uint128_t, std::pair<float, std::vector<unsigned int>>> caches;

            // The order of all layers after a loaded filament, or after none.
            struct GroupOrder
            {
                std::vector<std::vector<unsigned int>> sequences;
                std::vector<float> costs;
                double purge() const { return std::accumulate(costs.begin(), costs.end(), 0.); }
            };
            auto order_after = [&](std::optional<unsigned int> current_extruder_id) {
                GroupOrder order;
                for (size_t layer = 0; layer < layer_filaments.size(); ++layer) {
                    const auto& curr_lf = layer_filaments[layer];

                    if (auto iter = custom_layer_sequence_map.find(layer); iter != custom_layer_sequence_map.end()) {
                        auto sequence_in_group = collect_filaments_in_groups<unsigned int>(groups[idx], iter->second);

                        float tmp_cost = 0;
                        std::optional<unsigned int>prev = current_extruder_id;
                        for (auto& f : sequence_in_group) {
                            if (prev) { tmp_cost += flush_matrix[idx][*prev][f]; }
                            prev = f;
                        }
                        order.costs.emplace_back(tmp_cost);

                        if (!sequence_in_group.empty())
                            current_extruder_id = sequence_in_group.back();
                        //insert an empty array
                        order.sequences.emplace_back(std::vector<unsigned int>());

                        continue;
                    }

                    std::vector<unsigned int>filament_used_in_group = collect_filaments_in_groups<unsigned int>(groups[idx], curr_lf);

                    std::vector<unsigned int>next_lf;
                    if (layer + 1 < layer_filaments.size())
                        next_lf = layer_filaments[layer + 1];
                    std::vector<unsigned int>filament_used_in_group_next_layer = collect_filaments_in_groups<unsigned int>(groups[idx], next_lf);

                    bool use_forcast = (filament_used_in_group.size() <= max_n_with_forcast && filament_used_in_group_next_layer.size() <= max_n_with_forcast);
                    float tmp_cost = 0;
                    std::vector<unsigned int>sequence;
                    uint128_t hash_key = extruders_to_hash_key(filament_used_in_group, filament_used_in_group_next_layer, current_extruder_id, use_forcast);
                    if (auto iter = caches.find(hash_key); iter != caches.end()) {
                        tmp_cost = iter->second.first;
                        sequence = iter->second.second;
                    }
                    else {
                        sequence = get_extruders_order(flush_matrix[idx], filament_used_in_group, filament_used_in_group_next_layer, current_extruder_id, use_forcast, &tmp_cost);
                        caches[hash_key] = { tmp_cost,sequence };
                    }

                    assert(sequence.size() == filament_used_in_group.size());

                    order.sequences.emplace_back(sequence);

                    if (!sequence.empty())
                        current_extruder_id = sequence.back();
                    order.costs.emplace_back(tmp_cost);
                }
                return order;
            };

            GroupOrder best = order_after(current_extruder_id);
            if (!current_extruder_id) {
                // Nothing is loaded. The listed filament stays the first one, unless the whole print purges less after another.
                for (unsigned int first : possible_first_filaments(groups[idx], layer_filaments, custom_layer_sequence_map)) {
                    GroupOrder order = order_after(first);
                    // The filament was not really loaded, so a change from it to the first printed one purges nothing.
                    for (size_t layer = 0; layer < order.sequences.size(); ++layer)
                        if (!order.sequences[layer].empty()) {
                            order.costs[layer] -= flush_matrix[idx][first][order.sequences[layer].front()];
                            break;
                        }
                    if (order.purge() < best.purge() - 0.01)
                        best = std::move(order);
                }
            }
            layer_sequences[idx] = std::move(best.sequences);
            group_costs[idx] = std::move(best.costs);
        });
        for (const std::vector<float>& costs : group_costs)
            for (float group_cost : costs)
                cost += group_cost;

        // get the final layer sequences
        // if only have one group,we need to check whether layer sequence[idx] is valid
        if (filament_sequences) {
            filament_sequences->clear();
            filament_sequences->resize(layer_filaments.size());
            int last_group_id = 0;
            //if last_group == 0,print group 0 first ,else print group 1 first
            if (!custom_layer_sequence_map.empty()) {
                const auto& first_layer = custom_layer_sequence_map.begin()->first;
                const auto& first_layer_filaments = custom_layer_sequence_map.begin()->second;
                assert(!first_layer_filaments.empty());

                // With two groups the start alternates each layer, so step back to layer 0.
                int first_group = group_of(first_layer_filaments.front());
                last_group_id = (group_count == 2 && (first_layer & 1)) ? 1 - first_group : first_group;
            }

            for (size_t layer = 0; layer < layer_filaments.size(); ++layer) {
                auto& curr_layer_seq = (*filament_sequences)[layer];
                if (custom_layer_sequence_map.find(layer) != custom_layer_sequence_map.end()) {
                    curr_layer_seq = custom_layer_sequence_map[layer];
                    if (!curr_layer_seq.empty()) {
                        last_group_id = group_of(curr_layer_seq.back());
                    }
                    continue;
                }
                // Reuse the group the last layer ended on, then the others in order.
                std::vector<int> group_order{last_group_id};
                for (int idx = 0; idx < (int)group_count; ++idx)
                    if (idx != last_group_id)
                        group_order.emplace_back(idx);
                for (int idx : group_order) {
                    if (!layer_sequences[idx].empty() && !layer_sequences[idx][layer].empty()) {
                        curr_layer_seq.insert(curr_layer_seq.end(), layer_sequences[idx][layer].begin(), layer_sequences[idx][layer].end());
                        last_group_id = idx;
                    }
                }
            }
        }

        return cost;
    }

    std::shared_ptr<const NozzleOrder> NozzleOrderCache::find(const Key& key) const
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        const auto it = m_orders.find(key);
        return it == m_orders.end() ? nullptr : it->second;
    }

    void NozzleOrderCache::store(const Key& key, const std::shared_ptr<const NozzleOrder>& order)
    {
        // Some tens of megabytes. Orders which do not fit are computed again.
        constexpr size_t max_stored_layers = 1000000;
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stored_layers + order->sequences.size() <= max_stored_layers && m_orders.emplace(key, order).second)
            m_stored_layers += order->sequences.size();
    }

    int reorder_filaments_for_multi_nozzle_extruder(const std::vector<unsigned int>& filament_lists,
        const MultiNozzleUtils::LayeredNozzleGroupResult& nozzle_group_result,
        const std::vector<std::vector<unsigned int>>& layer_filaments,
        const std::vector<FlushMatrix>& flush_matrix,
        const std::function<bool(int, std::vector<int>&)>& get_custom_seq,
        LayerSequences* layer_sequences,
        const MultiNozzleUtils::NozzleStatusRecorder& initial_status,
        NozzleOrderCache* order_cache)
    {
        std::map<int,std::set<unsigned int>> nozzle_filament_groups;
        std::map<int,std::set<int>> extruder_to_nozzle;

        for(auto filament_idx : filament_lists){
            auto nozzle_info = nozzle_group_result.get_nozzle_for_filament(filament_idx, -1);
            if (!nozzle_info)
                continue;
            nozzle_filament_groups[nozzle_info->group_id].insert(filament_idx);
            extruder_to_nozzle[nozzle_info->extruder_id].insert(nozzle_info->group_id);
        }

        std::map<size_t, std::vector<unsigned int>>custom_layer_sequence_map;// save the filament sequences of custom layer
        for (size_t layer = 0; layer < layer_filaments.size(); ++layer){
            const auto& curr_lf = layer_filaments[layer];
            std::vector<int> custom_filament_seq;
            if (get_custom_seq && get_custom_seq(layer, custom_filament_seq) && !custom_filament_seq.empty()) {
                std::vector<unsigned int> unsign_custom_extruder_seq;
                for (int extruder : custom_filament_seq) {
                    unsigned int unsign_extruder = static_cast<unsigned int>(extruder) - 1;
                    auto it = std::find(layer_filaments[layer].begin(), layer_filaments[layer].end(), unsign_extruder);
                    if (it != layer_filaments[layer].end())
                        unsign_custom_extruder_seq.emplace_back(unsign_extruder);
                }
                assert(layer_filaments[layer].size() == unsign_custom_extruder_seq.size());

                custom_layer_sequence_map[layer] = unsign_custom_extruder_seq;
            }
        }


        bool store_sequence = layer_sequences != nullptr;

        int cost = 0;
        // Every nozzle orders its own filaments, whatever the other nozzles do.
        std::vector<NozzleOrderCache::Key> order_keys;
        std::vector<int> nozzle_of_order;
        for (const auto& [nozzle_id, filament_in_nozzle] : nozzle_filament_groups) {
            int extruder_id = 0;
            for(auto& [ext, nozzle_set] : extruder_to_nozzle){
                if(nozzle_set.count(nozzle_id)){
                    extruder_id = ext;
                    break;
                }
            }

            const int initial_fil = initial_status.get_filament_in_nozzle(nozzle_id);
            const bool valid_initial_fil = initial_fil >= 0 && initial_fil < static_cast<int>(flush_matrix[extruder_id].size());
            order_keys.push_back({ extruder_id, valid_initial_fil ? initial_fil : -1, { filament_in_nozzle.begin(), filament_in_nozzle.end() } });
            nozzle_of_order.push_back(nozzle_id);
        }

        std::vector<std::shared_ptr<const NozzleOrder>> nozzle_orders(order_keys.size());
        std::vector<size_t> unknown_orders;
        for (size_t i = 0; i < order_keys.size(); ++i) {
            if (order_cache && store_sequence)
                nozzle_orders[i] = order_cache->find(order_keys[i]);
            if (!nozzle_orders[i])
                unknown_orders.push_back(i);
        }
        tbb::parallel_for(size_t(0), unknown_orders.size(), [&](size_t i) {
            const NozzleOrderCache::Key& key = order_keys[unknown_orders[i]];
            const std::optional<unsigned int> initial_fil_id = key.loaded_filament < 0 ? std::nullopt : std::optional<unsigned int>(key.loaded_filament);
            auto order = std::make_shared<NozzleOrder>();
            order->cost = reorder_filaments_for_minimum_flush_volume_base(key.filaments, layer_filaments, flush_matrix[key.extruder_id], get_custom_seq,
                                                                          store_sequence ? &order->sequences : nullptr, initial_fil_id);
            if (order_cache && store_sequence)
                order_cache->store(key, order);
            nozzle_orders[unknown_orders[i]] = std::move(order);
        });

        std::map<int, const LayerSequences*> nozzle_filament_sequences;
        for (size_t i = 0; i < nozzle_orders.size(); ++i) {
            cost += nozzle_orders[i]->cost;
            nozzle_filament_sequences.emplace(nozzle_of_order[i], &nozzle_orders[i]->sequences);
        }

        if(!store_sequence)
            return cost;

        std::vector<int> extruders;
        std::map<int, std::vector<int>> nozzles_per_extruder;
        for (auto& [extruder_id, nozzle_set] : extruder_to_nozzle) {
            extruders.push_back(extruder_id);
            nozzles_per_extruder[extruder_id] = std::vector<int>(
                nozzle_set.begin(), nozzle_set.end()
            );
        }

        std::vector<unsigned int>& out_seq = layer_sequences->filaments;
        out_seq.clear();
        layer_sequences->layer_ends.clear();
        layer_sequences->layer_ends.reserve(layer_filaments.size());

        // No filament in filament_lists resolved to a nozzle in nozzle_group_result
        // (e.g. a degenerate input where a layer references a filament index outside the range's
        // grouping map). Emit each layer's filaments in their given order so the caller still gets a
        // valid per-layer sequence, and skip the cross-nozzle reorder. Guards the unchecked
        // max_element(extruders) below, which would dereference end() on an empty range.
        if (extruders.empty()) {
            for (const std::vector<unsigned int>& layer : layer_filaments) {
                out_seq.insert(out_seq.end(), layer.begin(), layer.end());
                layer_sequences->end_layer();
            }
            return cost;
        }

        auto get_extruder_for_filament = [nozzle_group_result](unsigned int filament_idx) {
            auto nozzle = nozzle_group_result.get_nozzle_for_filament(filament_idx, -1);
            if (!nozzle)
                return -1;
            return nozzle->extruder_id;
            };

        auto get_nozzle_idx_for_filament = [nozzles_per_extruder, nozzle_group_result](unsigned int filament_idx)->int {
            auto nozzle = nozzle_group_result.get_nozzle_for_filament(filament_idx, -1);
            if (!nozzle)
                return -1;
            return std::find(nozzles_per_extruder.at(nozzle->extruder_id).begin(), nozzles_per_extruder.at(nozzle->extruder_id).end(), nozzle->group_id) - nozzles_per_extruder.at(nozzle->extruder_id).begin();
            };

        // The position of an extruder id in extruders, 0 when it has none.
        auto get_idx_in_extruders = [&extruders](int extruder_id) -> int {
            auto it = std::find(extruders.begin(), extruders.end(), extruder_id);
            return it == extruders.end() ? 0 : static_cast<int>(std::distance(extruders.begin(), it));
            };

        int last_extruder_idx = get_idx_in_extruders(initial_status.get_current_extruder_id());
        // set size to max extruder_id in case extruder_id is not continuous
        std::vector<int> last_nozzle_idx(*std::max_element(extruders.begin(),extruders.end()) + 1,0);
        for (int ext_id = 0; ext_id < static_cast<int>(last_nozzle_idx.size()); ext_id++) {
            int initial_nozzle = initial_status.get_nozzle_in_extruder(ext_id);
            auto ext_nozzles = nozzles_per_extruder[ext_id];
            auto it = std::find(ext_nozzles.begin(), ext_nozzles.end(), initial_nozzle);
            if (it != ext_nozzles.end())
                last_nozzle_idx[ext_id] = static_cast<int>(std::distance(ext_nozzles.begin(), it));
        }

        // The sequences of each extruder's nozzles, in the order of nozzles_per_extruder.
        std::vector<std::vector<const LayerSequences*>> sequences_per_extruder(extruders.size());
        for (size_t i = 0; i < extruders.size(); ++i)
            for (int nozzle_id : nozzles_per_extruder[extruders[i]])
                sequences_per_extruder[i].push_back(nozzle_filament_sequences.at(nozzle_id));

        std::vector<int> curr_last_nozzle_idx;
        for (size_t layer = 0; layer < layer_filaments.size(); ++layer) {
            if (auto custom_layer = custom_layer_sequence_map.find(layer); custom_layer != custom_layer_sequence_map.end()) {
                const std::vector<unsigned int>& custom_seq = custom_layer->second;
                out_seq.insert(out_seq.end(), custom_seq.begin(), custom_seq.end());
                layer_sequences->end_layer();
                if (!custom_seq.empty()) {
                    last_extruder_idx = get_idx_in_extruders(get_extruder_for_filament(custom_seq.back()));
                    for (auto filament : custom_seq) {
                        int cur_ext_id = get_extruder_for_filament(filament);
                        last_nozzle_idx[cur_ext_id] = get_nozzle_idx_for_filament(filament);
                    }
                }
                continue;
            }

            int curr_last_extruder_idx = last_extruder_idx;
            curr_last_nozzle_idx = last_nozzle_idx;
            for (int i = 0; i < extruders.size(); ++i) {
                int extruder_idx = last_extruder_idx + i;
                if (extruder_idx >= static_cast<int>(extruders.size()))
                    extruder_idx -= static_cast<int>(extruders.size());
                int extruder_id = extruders[extruder_idx];
                const auto& base_nozzles = sequences_per_extruder[extruder_idx];

                bool has_seq = false;
                if (last_nozzle_idx[extruder_id] == -1)
                    last_nozzle_idx[extruder_id] = 0;

                // Keep the first hotend and each hotend's internal filament order. Of the
                // remaining blocks, finish on one this tool can reuse on the next layer.
                // A forced layer already has a fixed order and cannot reuse this choice.
                const bool can_reuse = base_nozzles.size() > 2 && layer + 1 < layer_filaments.size() &&
                                       custom_layer_sequence_map.count(layer + 1) == 0;
                int    reusable_idx = -1;
                size_t block_begin = 0, block_end = 0;
                for (int j = 0; j < base_nozzles.size(); ++j) {
                    int nozzle_idx = last_nozzle_idx[extruder_id] + j;
                    if (nozzle_idx >= static_cast<int>(base_nozzles.size()))
                        nozzle_idx -= static_cast<int>(base_nozzles.size());
                    const LayerSequences& layers     = *base_nozzles[nozzle_idx];
                    const unsigned int*   frag_begin = layers.begin(layer);
                    const unsigned int*   frag_end   = layers.end(layer);
                    if (frag_begin == frag_end)
                        continue;
                    if (can_reuse && has_seq && layers.begin(layer + 1) != layers.end(layer + 1)) {
                        reusable_idx = nozzle_idx;
                        block_begin  = out_seq.size();
                        block_end    = block_begin + (frag_end - frag_begin);
                    }
                    has_seq = true;
                    curr_last_nozzle_idx[extruder_id] = nozzle_idx;
                    out_seq.insert(out_seq.end(), frag_begin, frag_end);
                }

                if (reusable_idx >= 0 && block_end < out_seq.size()) {
                    std::rotate(out_seq.begin() + block_begin, out_seq.begin() + block_end, out_seq.end());
                    curr_last_nozzle_idx[extruder_id] = reusable_idx;
                }

                if (has_seq)
                    curr_last_extruder_idx = extruder_idx;
            }
            last_extruder_idx = curr_last_extruder_idx;
            last_nozzle_idx = curr_last_nozzle_idx;
            layer_sequences->end_layer();
        }
        return cost;
    }

    int reorder_filaments_for_multi_nozzle_extruder(const std::vector<unsigned int>& filament_lists,
        const MultiNozzleUtils::LayeredNozzleGroupResult& nozzle_group_result,
        const std::vector<std::vector<unsigned int>>& layer_filaments,
        const std::vector<FlushMatrix>& flush_matrix,
        const std::function<bool(int, std::vector<int>&)> get_custom_seq,
        std::vector<std::vector<unsigned int>>* filament_sequences,
        const MultiNozzleUtils::NozzleStatusRecorder& initial_status)
    {
        LayerSequences layer_sequences;
        const int cost = reorder_filaments_for_multi_nozzle_extruder(filament_lists, nozzle_group_result, layer_filaments, flush_matrix, get_custom_seq,
                                                                     filament_sequences ? &layer_sequences : nullptr, initial_status);
        if (filament_sequences) {
            filament_sequences->clear();
            filament_sequences->reserve(layer_sequences.size());
            for (size_t layer = 0; layer < layer_sequences.size(); ++layer)
                filament_sequences->emplace_back(layer_sequences.begin(layer), layer_sequences.end(layer));
        }
        return cost;
    }
}
