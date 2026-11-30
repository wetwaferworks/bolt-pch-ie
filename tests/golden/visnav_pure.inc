// ---- region png ----
// ---------------- base64 + stored-deflate PNG (engine encoder format) ----------------
static bool b64decode(const std::string& in, std::vector<uint8_t>& out) {
  auto val = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  out.clear(); uint32_t acc = 0; int bits = 0;
  for (char c : in) { if (c == '=') break; const int v = val(c); if (v < 0) continue; acc = (acc << 6) | uint32_t(v); bits += 6; if (bits >= 8) { bits -= 8; out.push_back(uint8_t((acc >> bits) & 0xFF)); } }
  return !out.empty();
}
static uint32_t be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
static bool png_decode(const std::vector<uint8_t>& png, int& w, int& h, std::vector<uint8_t>& rgb, std::string& err) {
  static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  if (png.size() < 8 || std::memcmp(png.data(), sig, 8) != 0) { err = "png signature"; return false; }
  size_t i = 8; std::vector<uint8_t> z; w = h = 0;
  while (i + 12 <= png.size()) {
    const uint32_t len = be32(&png[i]);
    const std::string type(reinterpret_cast<const char*>(&png[i + 4]), 4);
    if (i + 12 + len > png.size()) { err = "png truncated"; return false; }
    const uint8_t* d = &png[i + 8];
    if (type == "IHDR") { w = int(be32(d)); h = int(be32(d + 4)); if (d[8] != 8 || d[9] != 2) { err = "png not RGB8"; return false; } }
    else if (type == "IDAT") z.insert(z.end(), d, d + len);
    else if (type == "IEND") break;
    i += 12 + len;
  }
  if (w <= 0 || h <= 0 || z.size() < 2) { err = "png no image"; return false; }
  size_t p = 2; std::vector<uint8_t> raw;
  for (;;) {
    if (p + 5 > z.size()) { err = "zlib truncated"; return false; }
    const uint8_t hd = z[p];
    if (((hd >> 1) & 3) != 0) { err = "not a stored deflate block"; return false; }
    const uint16_t L = uint16_t(z[p + 1] | (z[p + 2] << 8));
    p += 5;
    if (p + L > z.size()) { err = "stored block truncated"; return false; }
    raw.insert(raw.end(), z.begin() + p, z.begin() + p + L);
    p += L;
    if (hd & 1) break;
  }
  const size_t stride = size_t(w) * 3;
  if (raw.size() < size_t(h) * (stride + 1)) { err = "png short raw"; return false; }
  rgb.resize(size_t(h) * stride);
  for (int y = 0; y < h; ++y) { if (raw[size_t(y) * (stride + 1)] != 0) { err = "png filter != 0"; return false; } std::memcpy(&rgb[size_t(y) * stride], &raw[size_t(y) * (stride + 1) + 1], stride); }
  return true;
}

// ---- region encoder ----
// ---------------- visnav encoder (pixels only) ----------------
// Pixel classes: F floor, W wall, P pit, L lamp, G glass, S sky. Nearest prototype (integer RGB distance),
// prototypes measured on the labeled probe fixture (visnav_enc.cfg). Bands = rows of the 320x180 frame where
// the floor of the k-th cell ahead projects for the fixed look pitch (camera geometry, measured on the
// probe fixture; independent of the maze).
struct Proto { int r, g, b; char c; };
struct EncCfg {
  std::vector<Proto> protos;
  int band_top[5] = {0, 99, 67, 43, 30};   // band k covers rows [band_top[k], band_bot[k])
  int band_bot[5] = {0, 127, 99, 67, 43};
  int strip_half = 18;                     // centre strip half width (px, 320-wide frame)
  int pit_pct = 25, lamp_pct = 20, glass_pct = 30;
  int lamp_beats_glass = 0;                // 1: L needs lamp > glass as well as lamp >= lamp_pct (scratch fix 2026-11-11)
  void defaults() {
    protos = {{235, 238, 242, 'F'}, {160, 165, 172, 'F'}, {120, 124, 130, 'F'}, {200, 120, 80, 'F'},
              {36, 46, 75, 'W'}, {48, 59, 94, 'W'}, {27, 34, 56, 'W'},
              {56, 58, 64, 'P'}, {74, 76, 80, 'P'}, {40, 42, 48, 'P'},
              {255, 230, 140, 'L'}, {210, 230, 240, 'G'}, {4, 4, 6, 'S'}};
  }
  bool load(const std::string& path, std::string& err) {
    std::ifstream f(path);
    if (!f) { err = "cannot open " + path; return false; }
    protos.clear();
    std::string line;
    while (std::getline(f, line)) {
      if (line.empty() || line[0] == '#' || line[0] == ';') continue;
      char key[32] = {0};
      if (std::sscanf(line.c_str(), "%31s", key) != 1) continue;
      const std::string k(key);
      if (k == "proto") { int r, g, b; char c; if (std::sscanf(line.c_str(), "proto %d %d %d %c", &r, &g, &b, &c) == 4) protos.push_back({r, g, b, c}); }
      else if (k == "band") { int i, t, bt; if (std::sscanf(line.c_str(), "band %d %d %d", &i, &t, &bt) == 3 && i >= 1 && i <= 4) { band_top[i] = t; band_bot[i] = bt; } }
      else if (k == "strip_half") std::sscanf(line.c_str(), "strip_half %d", &strip_half);
      else if (k == "pit_pct") std::sscanf(line.c_str(), "pit_pct %d", &pit_pct);
      else if (k == "lamp_pct") std::sscanf(line.c_str(), "lamp_pct %d", &lamp_pct);
      else if (k == "glass_pct") std::sscanf(line.c_str(), "glass_pct %d", &glass_pct);
      else if (k == "lamp_beats_glass") std::sscanf(line.c_str(), "lamp_beats_glass %d", &lamp_beats_glass);
    }
    if (protos.empty()) { err = "no prototypes in " + path; return false; }
    return true;
  }
};
static char px_class(const EncCfg& c, int r, int g, int b) {
  long best = -1; char s = '?';
  for (const auto& p : c.protos) { const long d = long(r - p.r) * (r - p.r) + long(g - p.g) * (g - p.g) + long(b - p.b) * (b - p.b); if (best < 0 || d < best) { best = d; s = p.c; } }
  return s;
}
enum CellSeen { kFloor = 0, kWall, kPit, kKey, kDoor, kExit, kLamp, kUnknown };
static const char* kSeenWord[8] = {"floor", "wall", "pit", "key", "door", "exit", "glow", "unknown"};
struct DirView {
  int cells[4] = {kUnknown, kUnknown, kUnknown, kUnknown};  // cell 1..4 ahead as seen (after occlusion walk)
  int n = 0;                                                  // number of cells described
  bool open_beyond = false;
  char band_cls[4] = {'?', '?', '?', '?'};                    // raw band verdicts
  std::string band_pct;                                       // per-band class percentages (log)
  int bpct[4][6] = {};                                        // per-band class percentages F W P L G S (ints; --reach ranging)
};
static DirView encode_dir(const EncCfg& c, int w, int h, const std::vector<uint8_t>& rgb) {
  DirView v;
  const double sx = double(w) / 320.0, sy = double(h) / 180.0;
  char raw[4];
  for (int k = 1; k <= 4; ++k) {
    int cnt[7] = {0, 0, 0, 0, 0, 0, 0};  // F W P L G S ?
    static const char C[7] = {'F', 'W', 'P', 'L', 'G', 'S', '?'};
    const int y0 = int(c.band_top[k] * sy), y1 = int(c.band_bot[k] * sy);
    const int x0 = int((160 - c.strip_half) * sx), x1 = int((160 + c.strip_half) * sx);
    int tot = 0;
    for (int y = std::max(0, y0); y < std::min(h, y1); ++y)
      for (int x = std::max(0, x0); x < std::min(w, x1); ++x) {
        const uint8_t* q = &rgb[(size_t(y) * w + x) * 3];
        const char pc = px_class(c, q[0], q[1], q[2]);
        int i = 6; for (int j = 0; j < 6; ++j) if (C[j] == pc) i = j;
        ++cnt[i]; ++tot;
      }
    tot = std::max(1, tot);
    char vb = 'F';
    if (cnt[3] * 100 >= c.lamp_pct * tot && (!c.lamp_beats_glass || cnt[3] > cnt[4])) vb = 'L';
    else if (cnt[4] * 100 >= c.glass_pct * tot) vb = 'G';
    else if (cnt[2] * 100 >= c.pit_pct * tot) vb = 'P';
    else { int b = 0; for (int j = 1; j < 7; ++j) if (cnt[j] > cnt[b]) b = j; vb = C[b]; if (vb == 'S' || vb == '?') vb = 'W'; }
    raw[k - 1] = vb; v.band_cls[k - 1] = vb;
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%sb%d[F%d W%d P%d L%d G%d S%d]", k > 1 ? " " : "", k, cnt[0] * 100 / tot, cnt[1] * 100 / tot, cnt[2] * 100 / tot,
                  cnt[3] * 100 / tot, cnt[4] * 100 / tot, cnt[5] * 100 / tot);
    v.band_pct += buf;
    for (int j = 0; j < 6; ++j) v.bpct[k - 1][j] = cnt[j] * 100 / tot;
  }
  // Occlusion walk: floor continues; anything else is the thing in that cell and hides what lies beyond.
  for (int k = 0; k < 4; ++k) {
    const char b = raw[k];
    int cs = kFloor;
    if (b == 'F') cs = kFloor;
    else if (b == 'W') cs = kWall;
    else if (b == 'P') cs = kPit;
    else if (b == 'G') cs = kDoor;
    else if (b == 'L') cs = (k + 1 < 4) ? (raw[k + 1] == 'L' ? kKey : kExit) : kLamp;  // raised block covers the next band too
    v.cells[k] = cs; v.n = k + 1;
    if (cs != kFloor) return v;
  }
  v.open_beyond = true;
  return v;
}
static std::string dir_phrase(const DirView& v) {
  std::string s;
  for (int k = 0; k < v.n; ++k) s += std::string(k ? ", " : "") + kSeenWord[v.cells[k]];
  if (v.open_beyond) s += ", more";
  return s;
}

// ---- region acts ----
static const char* kRel[4] = {"forward", "right", "back", "left"};
enum Act { kFwd = 0, kRight, kBack, kLeft, kTake, kOpen, kNAct };
static const char* kActWord[kNAct] = {"forward", "right", "back", "left", "take", "open"};

// ---- region gate ----
// ---------------- one decision: shared by --nav and --policy-test ----------------
struct DecideIn {
  std::string phrase[4];   // pixel-derived description per relative direction
  int cell1[4] = {7, 7, 7, 7};  // encoder verdict for the next cell per direction
  int nvis[4] = {0, 0, 0, 0};   // agent's own dead-reckoned visit count of that next cell
  bool shut[4] = {false, false, false, false};  // --way-shut: own memory of a timed-out walk from this pose in that direction
  int occ[4] = {7, 7, 7, 7};    // first non-floor cell kind per direction (kUnknown if the view is all floor)
  int occ_at[4] = {0, 0, 0, 0}; // its 1-based cell index (0 = none)
  int reach = 0;                // --reach N: interaction range in world blocks (0 = off)
  int occ_world[4] = {0, 0, 0, 0};  // world blocks to that occluder (occluder_world; 0 = none)
  bool key_clean[4] = {true, true, true, true};  // key bands glass-free (ranged take guard)
  bool reach_miss[4] = {false, false, false, false};  // own memory: a ranged interaction from this cell that way was refused / failed
  bool carrying = false;
  std::string recent;      // last moves (agent's own)
  std::string ascii;       // --obs ascii: checked Nemo View rows for the live view (empty = pixels only, prompt unchanged)
};
struct DecideOut {
  std::string obs, blank, leaf_log;
  float P[kNAct], PB[kNAct];
  bool allowed[kNAct];
  int take_w = 0, open_w = 0;  // world blocks to the take / open target (1 = right next to Little Nemo)
  int take_r = -1, open_r = -1, n_allowed = 0, raw_top = 0, pol_top = -1, blank_top = -1, choice = -1;
  size_t ntok = 0;
  double secs = 0;
};
static std::string mem_word(int n) { return n == 0 ? std::string("new") : (n == 1 ? std::string("walked once") : "walked " + std::to_string(n) + " times"); }
// visit tag per direction: a shut direction is never "(new)"
static std::string dir_tag(const DecideIn& in, int r) { return in.shut[r] ? std::string("shut") : mem_word(in.nvis[r]); }
// first non-floor occluder of an encoded view (kUnknown/0 if the view is all floor)
static void first_occluder(const DirView& v, int& kind, int& at) {
  kind = kUnknown; at = 0;
  for (int k = 0; k < v.n; ++k) if (v.cells[k] != kFloor) { kind = v.cells[k]; at = k + 1; return; }
}
// --reach ranging (pure). Band 1 of the lit glass door one block ahead: lamp light + glass over floor (measured, B1).
static bool glass_at_feet(const DirView& v) { return v.bpct[0][3] >= 3 && v.bpct[0][4] >= 12 && v.bpct[0][0] < 70; }
// world blocks to the first occluder (1 maze cell = 1 world block); 0 if none
static int occluder_world(const DirView& v, int kind, int at) {
  if (at <= 0) return 0;
  if (kind == kDoor && at == 2 && glass_at_feet(v)) return 1;
  return at;
}
// a key read at band `at` covers bands at and at+1; ranged take only if those bands carry no glass (d030 door read as key)
static bool key_bands_clean(const DirView& v, int at) {
  if (at <= 0) return false;
  for (int k = at - 1; k <= std::min(at, 3); ++k) if (v.bpct[k][4] > 10) return false;
  return true;
}
static void gate(const DecideIn& in, DecideOut& o);
// observation text (live view and blank control); pure. --reach: a ranged target (2+ blocks, or the band-2 door at 1)
// is tagged in the LIVE view only ("; the door is within reach"); the blank control never carries it.
static void build_obs(const DecideIn& in, DecideOut& o) {
  o.obs.clear(); o.blank.clear(); o.leaf_log.clear();
  DecideOut g; if (in.reach > 0) gate(in, g);
  for (int r = 0; r < 4; ++r) {
    const bool walk = in.cell1[r] == kFloor || in.cell1[r] == kExit;
    std::string rt;
    if (in.reach > 0 && walk) {
      if (g.take_r == r && in.occ[r] == kKey) rt = "; the key is within reach";
      else if (g.open_r == r && in.occ[r] == kDoor) rt = "; the door is within reach";
    }
    o.obs += std::string(kRel[r]) + ": " + in.phrase[r] + ((walk || in.shut[r]) ? " (" + dir_tag(in, r) + rt + ")" : "") + "\n";
    o.blank += std::string(kRel[r]) + ": unknown (" + dir_tag(in, r) + ")\n";
  }
  o.obs += in.ascii;  // live view only; the blank control never carries it
  const std::string tail = std::string("key carried: ") + (in.carrying ? "yes" : "no") + "\nlast moves: " + in.recent;
  o.obs += tail; o.blank += tail;
}
// vision-only allowed set (the hard gate); pure. Without any shut direction this is exactly the pre-fix rule.
static void gate(const DecideIn& in, DecideOut& o) {
  for (int k = 0; k < kNAct; ++k) o.allowed[k] = false;
  o.take_r = o.open_r = -1; o.take_w = o.open_w = 0;
  for (int r = 0; r < 4; ++r) {
    const int c1 = in.cell1[r];
    if (!in.shut[r]) {  // the way is shut: one timed-out walk drops this direction from the walk leaves
      if (c1 == kFloor || c1 == kExit) o.allowed[r] = true;
      if (c1 == kKey && in.carrying) o.allowed[r] = true;  // only one key exists: once carried, a raised glow may be the exit (a wrong guess just bumps)
    }
    if (c1 == kKey && !in.carrying && o.take_r < 0) o.take_r = r;
    if (c1 == kDoor && in.carrying && o.open_r < 0) o.open_r = r;
    // a raised door one cell ahead is seen as "floor, door" (band 1 = the floor at its feet). Promote it to "next to
    // Little Nemo" ONLY after a walk that way was blocked; a far door down a hallway never makes open a leaf.
    if (in.shut[r] && in.carrying && o.open_r < 0 && c1 == kFloor && in.occ[r] == kDoor && in.occ_at[r] == 2) o.open_r = r;
    if (o.take_r == r && o.take_w == 0) o.take_w = 1;
    if (o.open_r == r && o.open_w == 0) o.open_w = 1;
    // --reach N: the first occluder that way is the right object within N world blocks, only floor in between
    if (in.reach > 0 && !in.reach_miss[r] && !(in.shut[r] && in.occ_at[r] >= 3)) {
      const int w = in.occ_world[r];
      if (w >= 1 && w <= in.reach) {
        if (in.occ[r] == kKey && !in.carrying && in.key_clean[r] && o.take_r < 0) { o.take_r = r; o.take_w = w; }
        if (in.occ[r] == kDoor && in.carrying && o.open_r < 0) { o.open_r = r; o.open_w = w; }
      }
    }
  }
  if (o.take_r >= 0) o.allowed[kTake] = true;
  if (o.open_r >= 0) o.allowed[kOpen] = true;
  o.n_allowed = 0; for (int k = 0; k < kNAct; ++k) o.n_allowed += o.allowed[k];
  if (o.n_allowed == 0) { for (int k = 0; k < 4; ++k) if (!in.shut[k]) { o.allowed[k] = true; ++o.n_allowed; } }
  if (o.n_allowed == 0) { for (int k = 0; k < 4; ++k) o.allowed[k] = true; o.n_allowed = 4; }
}
// own memory of shut directed edges (odometry cell + absolute direction); pure
struct ShutMemory {
  std::set<std::tuple<int, int, int>> e;
  void mark(int x, int y, int d) { e.insert(std::make_tuple(x, y, d)); }
  void clear(int x, int y, int d) { e.erase(std::make_tuple(x, y, d)); }
  bool is_shut(int x, int y, int d) const { return e.count(std::make_tuple(x, y, d)) != 0; }
};
// fill the --reach fields of one direction from its encoded view (pure)
static void reach_fields(const DirView& v, DecideIn& in, int r) {
  in.occ_world[r] = occluder_world(v, in.occ[r], in.occ_at[r]);
  in.key_clean[r] = in.occ[r] == kKey ? key_bands_clean(v, in.occ_at[r]) : true;
}
