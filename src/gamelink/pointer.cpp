/**
 * @file src/gamelink/pointer.cpp
 * @brief Definitions for GameLink mouse mode: a client asks for its stream's mouse input and a visible cursor.
 */
// local includes
#include "src/gamelink/pointer.h"

#include "src/gamelink/stream_shell.h"
#include "src/logging.h"

using namespace std::literals;

namespace gamelink::pointer {
  std::string_view result_name(result_e result) {
    switch (result) {
      case result_e::on:
        return "on"sv;
      case result_e::off:
        return "off"sv;
      case result_e::none:
        break;
    }
    return "none"sv;
  }

  void registry_t::set_listener(listener_t listener) {
    std::lock_guard lock {mutex_};
    listener_ = std::move(listener);
  }

  void registry_t::stream_started(const std::string &cert) {
    std::lock_guard lock {mutex_};
    const bool was_visible = on_count_ > 0;
    auto &entry = clients_[cert];
    ++entry.streams;
    ++streams_;
    entry.on = false;
    changed(was_visible);
  }

  void registry_t::stream_stopped(const std::string &cert) {
    std::lock_guard lock {mutex_};
    const auto it = clients_.find(cert);
    if (it == clients_.end()) {
      return;
    }
    const bool was_visible = on_count_ > 0;
    if (streams_ > 0) {
      --streams_;
    }
    if (--it->second.streams == 0) {
      clients_.erase(it);
    }
    changed(was_visible);
  }

  result_e registry_t::request(const std::string &cert, bool on) {
    std::lock_guard lock {mutex_};
    const auto it = clients_.find(cert);
    if (it == clients_.end()) {
      return result_e::none;
    }
    const bool was_visible = on_count_ > 0;
    it->second.on = on;
    changed(was_visible);
    return on ? result_e::on : result_e::off;
  }

  bool registry_t::accepts(std::string_view cert) {
    if (on_count_.load(std::memory_order_relaxed) == 0) {
      return false;
    }
    std::lock_guard lock {mutex_};
    const auto it = clients_.find(cert);
    return it != clients_.end() && it->second.on;
  }

  bool registry_t::visible() {
    return on_count_ > 0;
  }

  void registry_t::reset() {
    std::lock_guard lock {mutex_};
    clients_.clear();
    streams_ = 0;
    on_count_ = 0;
  }

  void registry_t::changed(bool was_visible) {
    std::size_t on = 0;
    for (const auto &[cert, entry] : clients_) {
      static_cast<void>(cert);
      on += entry.on ? 1 : 0;
    }
    on_count_ = on;
    const bool now_visible = on > 0;
    // With no stream left the stream shell restores the cursor itself; hiding it again first would only flicker.
    if (now_visible != was_visible && streams_ > 0 && listener_) {
      listener_(now_visible);
    }
  }

  registry_t &registry() {
    static registry_t instance;
    static const bool wired = []() {
      instance.set_listener([](bool visible) {
        BOOST_LOG(info) << "GameLink: mouse mode "sv << (visible ? "on, cursor shown"sv : "off, cursor hidden"sv);
        shell::set_pointer_visible(visible);
      });
      return true;
    }();
    static_cast<void>(wired);
    return instance;
  }

  bool accepts(std::string_view cert) {
    return registry().accepts(cert);
  }
}  // namespace gamelink::pointer
