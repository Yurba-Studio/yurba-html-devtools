#pragma once
#include <yurba/html/devtools/devtools.h>

namespace yurba::html::devtools
{
	namespace remote
	{
		struct target
		{
				std::string id;
				std::string type = "page";
				std::string title;
				std::string url;
		};

		// called on the server's threads
		class provider
		{
			public:
				virtual ~provider() = default;
				virtual std::vector<target> targets() = 0;
				// fills the target's half of the ends; the session takes the page's backend over from its devtools
				virtual bool target_ends(const std::string& id, session::ends& e) = 0;

				// may return before the page has loaded
				virtual std::string open(const std::string& /*url*/) { return std::string(); }

				virtual bool close(const std::string& /*id*/) { return false; }

				// brings the target to the front (shows its tab)
				virtual bool activate(const std::string& /*id*/) { return false; }

				virtual void quit() {}

				virtual std::string product() { return "Yurba"; }
		};

		// a free port for 0; prints the port to stderr; 0 on failure
		int start(int port, std::shared_ptr<provider> p, std::string* error = nullptr);
		void stop();
		int port();

		int port_from_command_line(const wchar_t* command_line);
	} // namespace remote

	std::string base64(const void* data, size_t size);
	// bgra is premultiplied
	bool encode_png(const void* bgra, int width, int height, int stride, std::string& png);
} // namespace yurba::html::devtools
