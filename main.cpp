#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {
constexpr int CAP = 48;
constexpr uint64_t NO_PAGE = UINT64_MAX;

#pragma pack(push, 1)
struct Record {
    char key[65];
    int32_t value;
    uint8_t alive;
};
struct Node {
    uint8_t leaf;
    uint16_t count;
    uint64_t next;
    Record records[CAP];
    uint64_t child[CAP + 1];
};
struct Header {
    char magic[8];
    uint64_t root;
    uint64_t pages;
};
#pragma pack(pop)

class Database {
public:
    Database() {
        file_ = std::fopen("file_storage.db", "r+b");
        if (!file_) {
            file_ = std::fopen("file_storage.db", "w+b");
            std::memset(&header_, 0, sizeof(header_));
            std::memcpy(header_.magic, "FSDBv1", 7);
            header_.root = 0;
            header_.pages = 1;
            write_header();
            Node root{};
            root.leaf = 1;
            root.next = NO_PAGE;
            write(0, root);
            std::fflush(file_);
        } else {
            std::fseek(file_, 0, SEEK_SET);
            if (std::fread(&header_, sizeof(header_), 1, file_) != 1 ||
                std::memcmp(header_.magic, "FSDBv1", 6) != 0) {
                std::fclose(file_);
                std::remove("file_storage.db");
                file_ = std::fopen("file_storage.db", "w+b");
                std::memset(&header_, 0, sizeof(header_));
                std::memcpy(header_.magic, "FSDBv1", 7);
                header_.pages = 1;
                write_header();
                Node root{};
                root.leaf = 1;
                root.next = NO_PAGE;
                write(0, root);
            }
        }
    }
    ~Database() { if (file_) std::fclose(file_); }

    void insert(const std::string& key, int value) {
        Record item = make_record(key, value);
        std::vector<Path> path;
        uint64_t page = header_.root;
        Node node;
        while (true) {
            read(page, node);
            if (node.leaf) break;
            int pos = 0;
            while (pos < node.count && compare(item, node.records[pos]) >= 0) ++pos;
            path.push_back({page, pos});
            page = node.child[pos];
        }
        int pos = lower_bound(node, item);
        if (pos < node.count && compare(node.records[pos], item) == 0) {
            if (!node.records[pos].alive) {
                node.records[pos].alive = 1;
                write(page, node);
                std::fflush(file_);
            }
            return;
        }
        bool lowered = pos == 0 && (node.count == 0 || compare(item, node.records[0]) < 0);
        if (node.count < CAP) {
            for (int i = node.count; i > pos; --i) node.records[i] = node.records[i - 1];
            node.records[pos] = item;
            ++node.count;
            write(page, node);
            if (lowered) propagate_lower_bound(path, item);
            std::fflush(file_);
            return;
        }

        std::array<Record, CAP + 1> all;
        for (int i = 0; i < pos; ++i) all[i] = node.records[i];
        all[pos] = item;
        for (int i = pos; i < CAP; ++i) all[i + 1] = node.records[i];
        const int left_count = (CAP + 1) / 2;
        Node right{};
        right.leaf = 1;
        right.next = node.next;
        right.count = CAP + 1 - left_count;
        for (int i = 0; i < left_count; ++i) node.records[i] = all[i];
        for (int i = 0; i < right.count; ++i) right.records[i] = all[left_count + i];
        node.count = left_count;
        uint64_t right_page = allocate(right);
        node.next = right_page;
        write(page, node);
        if (lowered) propagate_lower_bound(path, node.records[0]);
        insert_into_parent(path, page, right.records[0], right_page);
        std::fflush(file_);
    }

    void erase(const std::string& key, int value) {
        Record item = make_record(key, value);
        uint64_t page = header_.root;
        Node node;
        while (true) {
            read(page, node);
            if (node.leaf) break;
            int pos = 0;
            while (pos < node.count && compare(item, node.records[pos]) >= 0) ++pos;
            page = node.child[pos];
        }
        int pos = lower_bound(node, item);
        if (pos == node.count || compare(node.records[pos], item) != 0 || !node.records[pos].alive) return;
        node.records[pos].alive = 0;
        write(page, node);
        std::fflush(file_);
    }

    void find(const std::string& key) {
        // Values are non-negative, so this routes to the leftmost leaf that
        // may contain the requested key even when a key spans leaf pages.
        Record probe = make_record(key, -1);
        uint64_t page = header_.root;
        Node node;
        while (true) {
            read(page, node);
            if (node.leaf) break;
            int pos = 0;
            while (pos < node.count && compare(probe, node.records[pos]) >= 0) ++pos;
            page = node.child[pos];
        }
        int pos = 0;
        while (pos < node.count && std::strcmp(node.records[pos].key, key.c_str()) < 0) ++pos;
        bool printed = false;
        while (true) {
            for (; pos < node.count; ++pos) {
                int cmp = std::strcmp(node.records[pos].key, key.c_str());
                if (cmp > 0) { std::cout << (printed ? "\n" : "null\n"); return; }
                if (cmp == 0 && node.records[pos].alive) {
                    if (printed) std::cout << ' ';
                    std::cout << node.records[pos].value;
                    printed = true;
                }
            }
            if (node.next == NO_PAGE) break;
            read(node.next, node);
            pos = 0;
            if (node.count == 0 || std::strcmp(node.records[0].key, key.c_str()) > 0) break;
        }
        std::cout << (printed ? "\n" : "null\n");
    }

private:
    struct Path { uint64_t page; int child_pos; };
    FILE* file_ = nullptr;
    Header header_{};

    static Record make_record(const std::string& key, int value) {
        Record r{};
        std::memcpy(r.key, key.data(), key.size());
        r.value = value;
        r.alive = 1;
        return r;
    }
    static int compare(const Record& a, const Record& b) {
        int c = std::strcmp(a.key, b.key);
        return c ? c : (a.value > b.value) - (a.value < b.value);
    }
    static int lower_bound(const Node& n, const Record& item) {
        int lo = 0, hi = n.count;
        while (lo < hi) { int mid = (lo + hi) / 2; if (compare(n.records[mid], item) < 0) lo = mid + 1; else hi = mid; }
        return lo;
    }
    long offset(uint64_t page) const { return static_cast<long>(sizeof(Header) + page * sizeof(Node)); }
    void read(uint64_t page, Node& n) { std::fseek(file_, offset(page), SEEK_SET); std::fread(&n, sizeof(n), 1, file_); }
    void write(uint64_t page, const Node& n) { std::fseek(file_, offset(page), SEEK_SET); std::fwrite(&n, sizeof(n), 1, file_); }
    void write_header() { std::fseek(file_, 0, SEEK_SET); std::fwrite(&header_, sizeof(header_), 1, file_); }
    uint64_t allocate(const Node& n) { uint64_t p = header_.pages++; write(p, n); write_header(); return p; }

    void propagate_lower_bound(const std::vector<Path>& path, const Record& minimum) {
        for (int i = static_cast<int>(path.size()) - 1; i >= 0; --i) {
            if (path[i].child_pos == 0) continue;
            Node parent; read(path[i].page, parent);
            parent.records[path[i].child_pos - 1] = minimum;
            parent.records[path[i].child_pos - 1].alive = 1;
            write(path[i].page, parent);
            return;
        }
    }

    void insert_into_parent(std::vector<Path>& path, uint64_t left, Record separator, uint64_t right) {
        while (!path.empty()) {
            Path where = path.back(); path.pop_back();
            Node parent; read(where.page, parent);
            int p = where.child_pos;
            if (parent.count < CAP) {
                for (int i = parent.count; i > p; --i) parent.records[i] = parent.records[i - 1];
                for (int i = parent.count + 1; i > p + 1; --i) parent.child[i] = parent.child[i - 1];
                parent.records[p] = separator;
                parent.child[p] = left;
                parent.child[p + 1] = right;
                ++parent.count;
                write(where.page, parent);
                return;
            }
            std::array<Record, CAP + 1> records;
            std::array<uint64_t, CAP + 2> children;
            for (int i = 0; i < p; ++i) records[i] = parent.records[i];
            records[p] = separator;
            for (int i = p; i < CAP; ++i) records[i + 1] = parent.records[i];
            for (int i = 0; i <= p; ++i) children[i] = parent.child[i];
            children[p] = left; children[p + 1] = right;
            for (int i = p + 1; i <= CAP; ++i) children[i + 1] = parent.child[i];
            const int middle = (CAP + 1) / 2;
            Record up = records[middle];
            Node sibling{}; sibling.leaf = 0; sibling.next = NO_PAGE;
            parent.count = middle;
            for (int i = 0; i < middle; ++i) parent.records[i] = records[i];
            for (int i = 0; i <= middle; ++i) parent.child[i] = children[i];
            sibling.count = CAP - middle;
            for (int i = 0; i < sibling.count; ++i) sibling.records[i] = records[middle + 1 + i];
            for (int i = 0; i <= sibling.count; ++i) sibling.child[i] = children[middle + 1 + i];
            uint64_t sibling_page = allocate(sibling);
            write(where.page, parent);
            left = where.page; right = sibling_page; separator = up;
        }
        Node new_root{};
        new_root.leaf = 0;
        new_root.count = 1;
        new_root.records[0] = separator;
        new_root.child[0] = left;
        new_root.child[1] = right;
        uint64_t root = allocate(new_root);
        header_.root = root;
        write_header();
    }
};
} // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Database db;
    int n;
    if (!(std::cin >> n)) return 0;
    std::string command, key;
    for (int i = 0; i < n; ++i) {
        std::cin >> command >> key;
        if (command == "find") db.find(key);
        else { int value; std::cin >> value; if (command == "insert") db.insert(key, value); else db.erase(key, value); }
    }
}
