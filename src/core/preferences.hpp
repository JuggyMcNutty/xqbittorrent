#pragma once

#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// qBittorrent's preferences, keyed as /api/v2/app/preferences names them, kept as one JSON object in
// <data>/preferences.json. Every key the WebUI reads has a default (qBittorrent's, adjusted for the console where
// noted), and keys this port doesn't act on are stored and returned as given, so the WebUI's options dialog
// round-trips. The console UI edits the same object.
namespace xqb {

class Preferences {
public:
	explicit Preferences(std::string path);

	// Loads the file over the defaults; a missing or broken file leaves the defaults.
	void load();
	bool save() const;

	nlohmann::json all() const;
	nlohmann::json get(const std::string &key) const;
	template <typename T>
	T value(const std::string &key) const
	{
		std::lock_guard lock(mu_);
		auto it = data_.find(key);
		if (it == data_.end() || it->is_null())
			return T{};
		try {
			return it->get<T>();
		} catch (const nlohmann::json::exception &) {
			return T{};
		}
	}
	// Merges changes (as /api/v2/app/setPreferences sends them), saves, and tells the listeners which keys changed.
	void set(const nlohmann::json &changes);

	using Listener = std::function<void(const std::vector<std::string> &changed)>;
	void on_change(Listener listener);

	static nlohmann::json defaults();

private:
	std::string path_;
	mutable std::mutex mu_;
	nlohmann::json data_;
	std::vector<Listener> listeners_;
};

} // namespace xqb
