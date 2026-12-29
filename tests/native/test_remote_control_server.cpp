#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "../../src/input/remote_control_server.h"

namespace fable2::stateprobe {
int CurrentState() { return 0; }
const char* CurrentStateName() { return "TestState"; }
std::string CurrentFrontEndValue() { return "DefaultScenario"; }
}  // namespace fable2::stateprobe

namespace {

void Require(bool ok, const std::string& message) {
  if (!ok) throw std::runtime_error(message);
}

class FakePresenter final : public rex::ui::Presenter {
 public:
  bool CaptureGuestOutput(rex::ui::RawImage& out) override {
    out.width = 8;
    out.height = 8;
    out.stride = 8 * 4;
    out.data.assign(out.height * out.stride, 0x80u);
    return true;
  }
};

class TcpClient {
 public:
  TcpClient(const std::string& host, int32_t port) {
    sock_ = ::socket(AF_INET, SOCK_STREAM, 0);
    Require(sock_ != kSockInvalid, "socket() failed");
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    Require(::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) == 1,
            "inet_pton failed in test client");
    Require(::connect(sock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0,
            "connect() failed in test client");
  }

  ~TcpClient() { CloseSock(sock_); }

  std::string Exchange(const std::string& json_line) {
    const std::string wire = json_line + "\n";
    size_t off = 0;
    while (off < wire.size()) {
      const int n = ::send(sock_, wire.data() + off,
                           static_cast<int>(wire.size() - off), 0);
      Require(n > 0, "send() failed in test client");
      off += static_cast<size_t>(n);
    }
    std::string resp;
    char ch = 0;
    while (true) {
      const int n = ::recv(sock_, &ch, 1, 0);
      Require(n > 0, "recv() failed in test client");
      if (ch == '\n') break;
      if (ch != '\r') resp.push_back(ch);
    }
    return resp;
  }

 private:
  sock_t sock_ = kSockInvalid;
};

struct TempDir {
  std::filesystem::path path;
  explicit TempDir(const char* prefix) {
    path = std::filesystem::temp_directory_path() /
           (std::string(prefix) +
            std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
    Require(std::filesystem::create_directories(path),
            "could not create temp dir");
  }
  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
};

void TestConstantTimeEqualsAndTokenHelpers(const std::filesystem::path& tmp) {
  Require(fable2::remote::ConstantTimeEquals("abc", "abc"), "equal strings");
  Require(!fable2::remote::ConstantTimeEquals("abc", "abd"), "diff char");
  Require(!fable2::remote::ConstantTimeEquals("abc", "ab"), "diff len");
  Require(fable2::remote::ConstantTimeEquals("", ""), "empty equal");

  const std::string t1 = fable2::remote::GenerateAuthToken();
  const std::string t2 = fable2::remote::GenerateAuthToken();
  Require(t1.size() == 64 && t2.size() == 64, "token should be 64 hex chars");
  Require(t1 != t2, "generated tokens should be random");
  for (char c : t1) {
    Require((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'),
            "token should be lowercase hex");
  }

  const auto tok_file = tmp / "remote_control.token";
  Require(fable2::remote::WriteOwnerOnlyTokenFile(tok_file, t1),
          "WriteOwnerOnlyTokenFile failed");
  std::ifstream in(tok_file);
  std::string content;
  std::getline(in, content);
  Require(content == t1, "token file content mismatch");

#ifndef _WIN32
  struct stat st{};
  Require(::stat(tok_file.c_str(), &st) == 0, "stat failed on token file");
  Require((st.st_mode & 0777) == 0600,
          "token file must have 0600 permissions on POSIX");

  // Symlink target must be rejected.
  const auto link_path = tmp / "token_symlink";
  std::filesystem::create_symlink(tmp / "other_target", link_path);
  Require(!fable2::remote::WriteOwnerOnlyTokenFile(link_path, t1),
          "WriteOwnerOnlyTokenFile must refuse symlinks");
  Require(!std::filesystem::exists(tmp / "other_target"),
          "symlink target must not be created");
#endif
}

void TestBindPolicyFailClosed(const std::filesystem::path& shot_dir) {
  fable2::remote::InputStateStore store;
  std::atomic<bool> pad_enabled{true};

  // 1. Invalid host must fail closed and never fall back to 0.0.0.0.
  fable2::testlog::ClearLogs();
  {
    fable2::remote::ControlServer server(&store, &pad_enabled);
    fable2::remote::ControlServer::Config cfg;
    cfg.host = "not-an-ipv4-host";
    cfg.port = 18810;
    cfg.token = "test-token";
    cfg.screenshot_dir = shot_dir;
    Require(!server.Start(cfg), "invalid host must fail Start()");
    Require(!server.Running(), "server must not be running after Start() fails");
  }
  for (const auto& line : fable2::testlog::SnapshotLogs()) {
    Require(line.find("using 0.0.0.0") == std::string::npos,
            "invalid host must never log 'using 0.0.0.0'");
  }

  // 2. Empty host must fail closed.
  {
    fable2::remote::ControlServer server(&store, &pad_enabled);
    fable2::remote::ControlServer::Config cfg;
    cfg.host = "";
    cfg.port = 18820;
    cfg.token = "test-token";
    cfg.screenshot_dir = shot_dir;
    Require(!server.Start(cfg), "empty host must fail Start()");
  }

  // 3. host = "localhost" must explicitly bind 127.0.0.1 and never 0.0.0.0.
  fable2::testlog::ClearLogs();
  {
    fable2::remote::ControlServer server(&store, &pad_enabled);
    fable2::remote::ControlServer::Config cfg;
    cfg.host = "localhost";
    cfg.port = 18830;
    cfg.token = "localhost-token";
    cfg.screenshot_dir = shot_dir;
    Require(server.Start(cfg), "localhost must bind 127.0.0.1");
    Require(server.BoundAddress() == "127.0.0.1",
            "host='localhost' must bind 127.0.0.1, got: " + server.BoundAddress());
    TcpClient client("127.0.0.1", server.BoundPort());
    const std::string resp =
        client.Exchange(R"({"cmd":"auth","token":"localhost-token"})");
    Require(resp.find(R"("ok":true)") != std::string::npos,
            "auth on localhost server failed: " + resp);
    server.Stop();
  }
  for (const auto& line : fable2::testlog::SnapshotLogs()) {
    Require(line.find("using 0.0.0.0") == std::string::npos,
            "localhost must never log 'using 0.0.0.0'");
    Require(line.find("0.0.0.0") == std::string::npos,
            "localhost must never bind or log 0.0.0.0: " + line);
  }
}

void TestEmptyTokenRejectsByDefault(const std::filesystem::path& shot_dir) {
  fable2::remote::InputStateStore store;
  std::atomic<bool> pad_enabled{true};
  FakePresenter presenter;

  fable2::remote::ControlServer server(&store, &pad_enabled);
  server.SetPresenterProvider([&]() -> rex::ui::Presenter* { return &presenter; });

  fable2::remote::ControlServer::Config cfg;
  cfg.host = "127.0.0.1";
  cfg.port = 18840;
  cfg.token = "";  // empty token, allow_insecure_unauthenticated = false
  cfg.screenshot_dir = shot_dir;
  Require(server.Start(cfg), "server start failed");

  TcpClient client("127.0.0.1", server.BoundPort());
  const std::string r1 = client.Exchange(R"({"cmd":"ping"})");
  Require(r1.find(R"("ok":false)") != std::string::npos,
          "empty token must reject ping: " + r1);

  const std::string r2 =
      client.Exchange(R"({"cmd":"screenshot","path":"shot.png"})");
  Require(r2.find(R"("ok":false)") != std::string::npos,
          "empty token must reject screenshot: " + r2);
  Require(!std::filesystem::exists(shot_dir / "shot.png"),
          "rejected screenshot must not create file");

  const std::string r3 = client.Exchange(
      R"({"cmd":"cvar","name":"mouse_look_scale","value":"512"})");
  Require(r3.find(R"("ok":false)") != std::string::npos,
          "empty token must reject cvar: " + r3);

  const std::string r4 = client.Exchange(R"({"cmd":"auth","token":""})");
  Require(r4.find(R"("ok":false)") != std::string::npos,
          "empty token must reject auth: " + r4);

  server.Stop();
}

void TestAuthLogRedactionCvarAndScreenshotConfinement(
    const std::filesystem::path& tmp) {
  const auto shot_dir = tmp / "screenshots";
  const auto escaped_dir = tmp / "escaped_subdir";
  const auto escaped_file = escaped_dir / "canary_screenshot.png";

  rex::cvar::RegisterTestCvar("f5_lua_path", "original_lua_path.lua");
  rex::cvar::RegisterTestCvar("mouse_look_scale", "256");

  fable2::remote::InputStateStore store;
  std::atomic<bool> pad_enabled{true};
  FakePresenter presenter;

  const std::string kToken = "canary-auth-token-1234";
  fable2::testlog::ClearLogs();

  fable2::remote::ControlServer server(&store, &pad_enabled);
  server.SetPresenterProvider([&]() -> rex::ui::Presenter* { return &presenter; });

  fable2::remote::ControlServer::Config cfg;
  cfg.host = "127.0.0.1";
  cfg.port = 18850;
  cfg.token = kToken;
  cfg.screenshot_dir = shot_dir;
  Require(server.Start(cfg), "server start failed");

  // 1. Unauthenticated client: screenshot and cvar must fail.
  {
    TcpClient client("127.0.0.1", server.BoundPort());
    const std::string r_shot =
        client.Exchange(R"({"cmd":"screenshot","path":"unauth.png"})");
    Require(r_shot.find(R"("ok":false)") != std::string::npos,
            "unauthenticated screenshot must fail: " + r_shot);
    Require(!std::filesystem::exists(shot_dir / "unauth.png"),
            "unauthenticated screenshot must not create file");

    const std::string r_cvar = client.Exchange(
        R"({"cmd":"cvar","name":"f5_lua_path","value":"canary_mutated_value"})");
    Require(r_cvar.find(R"("ok":false)") != std::string::npos,
            "unauthenticated cvar must fail: " + r_cvar);
    Require(rex::cvar::GetFlagByName("f5_lua_path") == "original_lua_path.lua",
            "unauthenticated cvar must not mutate f5_lua_path");

    // Wrong token must fail.
    const std::string r_bad =
        client.Exchange(R"({"cmd":"auth","token":"wrong-secret-token"})");
    Require(r_bad.find(R"("ok":false)") != std::string::npos,
            "bad token must fail: " + r_bad);

    // Malformed auth JSON must also be redacted in logs.
    const std::string r_malformed =
        client.Exchange(R"({"cmd":"auth","token":"canary-malformed-secret)");
    Require(r_malformed.find(R"("ok":false)") != std::string::npos,
            "malformed auth must fail: " + r_malformed);
  }

  // 2. Authenticated client: verify log redaction, cvar allowlist, and screenshot confinement.
  {
    TcpClient client("127.0.0.1", server.BoundPort());
    const std::string r_auth =
        client.Exchange(R"({"cmd":"auth","token":"canary-auth-token-1234"})");
    Require(r_auth.find(R"("ok":true)") != std::string::npos,
            "valid auth must succeed: " + r_auth);

    // Sensitive cvar f5_lua_path must be rejected even when authenticated.
    const std::string r_f5_set = client.Exchange(
        R"({"cmd":"cvar","name":"f5_lua_path","value":"canary_mutated_value"})");
    Require(r_f5_set.find(R"("ok":false)") != std::string::npos,
            "f5_lua_path mutation must be rejected: " + r_f5_set);
    Require(rex::cvar::GetFlagByName("f5_lua_path") == "original_lua_path.lua",
            "f5_lua_path must remain unchanged");

    const std::string r_f5_get =
        client.Exchange(R"({"cmd":"cvar","name":"f5_lua_path"})");
    Require(r_f5_get.find(R"("ok":false)") != std::string::npos,
            "f5_lua_path read must be rejected: " + r_f5_get);

    // Allowlisted safe debug cvar must succeed.
    const std::string r_safe = client.Exchange(
        R"({"cmd":"cvar","name":"mouse_look_scale","value":"512"})");
    Require(r_safe.find(R"("ok":true)") != std::string::npos,
            "allowlisted cvar must succeed: " + r_safe);
    Require(rex::cvar::GetFlagByName("mouse_look_scale") == "512",
            "mouse_look_scale should be updated to 512");

    // Screenshot: valid relative path inside root succeeds.
    const std::string r_ok_shot =
        client.Exchange(R"({"cmd":"screenshot","path":"nested/valid.png"})");
    Require(r_ok_shot.find(R"("ok":true)") != std::string::npos,
            "valid confined screenshot must succeed: " + r_ok_shot);
    const auto valid_png = shot_dir / "nested" / "valid.png";
    Require(std::filesystem::is_regular_file(valid_png),
            "valid screenshot file was not created");
    {
      std::ifstream png_in(valid_png, std::ios::binary);
      unsigned char hdr[8]{};
      png_in.read(reinterpret_cast<char*>(hdr), 8);
      const unsigned char kPngSig[8] = {0x89, 0x50, 0x4E, 0x47,
                                        0x0D, 0x0A, 0x1A, 0x0A};
      Require(std::memcmp(hdr, kPngSig, 8) == 0, "valid PNG signature expected");
    }

    // Screenshot: absolute path escaping root must fail and not create file/dir.
    const std::string r_abs_escape = client.Exchange(
        std::string(R"({"cmd":"screenshot","path":")") +
        fable2::remote::json_min::JEsc(escaped_file.string()) + R"("})");
    Require(r_abs_escape.find(R"("ok":false)") != std::string::npos,
            "absolute escape path must fail: " + r_abs_escape);
    Require(!std::filesystem::exists(escaped_file),
            "escaped screenshot file must not be created");
    Require(!std::filesystem::exists(escaped_dir),
            "escaped parent directory must not be created");

    // Screenshot: ../ traversal must fail.
    const std::string r_trav1 =
        client.Exchange(R"({"cmd":"screenshot","path":"../outside.png"})");
    Require(r_trav1.find(R"("ok":false)") != std::string::npos,
            "../ traversal must fail: " + r_trav1);
    Require(!std::filesystem::exists(tmp / "outside.png"),
            "../outside.png must not be created");

    const std::string r_trav2 =
        client.Exchange(R"({"cmd":"screenshot","path":"nested/../../outside2.png"})");
    Require(r_trav2.find(R"("ok":false)") != std::string::npos,
            "nested ../ traversal must fail: " + r_trav2);
    Require(!std::filesystem::exists(tmp / "outside2.png"),
            "outside2.png must not be created");

    const std::string r_trav3 =
        client.Exchange(R"({"cmd":"screenshot","path":"..\\outside3.png"})");
    Require(r_trav3.find(R"("ok":false)") != std::string::npos,
            "backslash .. traversal must fail: " + r_trav3);

#ifndef _WIN32
    // Screenshot: symlink directory escaping root must fail.
    const auto symlink_outside_dir = tmp / "symlink_target_dir";
    std::filesystem::create_directories(symlink_outside_dir);
    std::filesystem::create_symlink(symlink_outside_dir, shot_dir / "linkdir");
    const std::string r_symdir =
        client.Exchange(R"({"cmd":"screenshot","path":"linkdir/escaped.png"})");
    Require(r_symdir.find(R"("ok":false)") != std::string::npos,
            "symlink directory escape must fail: " + r_symdir);
    Require(!std::filesystem::exists(symlink_outside_dir / "escaped.png"),
            "symlink directory escape must not create file");

    // Screenshot: dangling symlink leaf escaping root must fail.
    const auto dangling_target = tmp / "dangling_escaped.png";
    std::filesystem::create_symlink(dangling_target, shot_dir / "dangling.png");
    const std::string r_symleaf =
        client.Exchange(R"({"cmd":"screenshot","path":"dangling.png"})");
    Require(r_symleaf.find(R"("ok":false)") != std::string::npos,
            "dangling symlink leaf must fail: " + r_symleaf);
    Require(!std::filesystem::exists(dangling_target),
            "dangling symlink target must not be created");
#endif
  }

  server.Stop();

  // Verify captured logs never contain any secret token and do contain [REDACTED].
  const auto logs = fable2::testlog::SnapshotLogs();
  bool saw_redacted = false;
  for (const auto& line : logs) {
    Require(line.find("canary-auth-token-1234") == std::string::npos,
            "auth token leaked into log: " + line);
    Require(line.find("wrong-secret-token") == std::string::npos,
            "wrong auth token leaked into log: " + line);
    Require(line.find("canary-malformed-secret") == std::string::npos,
            "malformed auth token leaked into log: " + line);
    if (line.find("[REDACTED]") != std::string::npos) {
      saw_redacted = true;
    }
  }
  Require(saw_redacted, "expected [REDACTED] in audit logs for auth command");

  // Direct WritePngRgb defense-in-depth check.
  std::vector<uint8_t> rgb(4 * 4 * 3, 0x42u);
  std::string write_err;
  Require(!fable2::framecapture::detail::WritePngRgb(
              escaped_file.string(), shot_dir, 4, 4, rgb.data(), &write_err),
          "direct WritePngRgb must reject path outside allowed_root");
  Require(!std::filesystem::exists(escaped_file),
          "direct WritePngRgb must not create escaped file");
}

}  // namespace

int main() {
  try {
    TempDir tmp("fable2-remote-control-test-");
    TestConstantTimeEqualsAndTokenHelpers(tmp.path);
    TestBindPolicyFailClosed(tmp.path / "bind-shots");
    TestEmptyTokenRejectsByDefault(tmp.path / "empty-token-shots");
    TestAuthLogRedactionCvarAndScreenshotConfinement(tmp.path / "full-test");
    std::cout << "All remote control server security tests passed.\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "FAILED: " << e.what() << "\n";
    return 1;
  }
}
