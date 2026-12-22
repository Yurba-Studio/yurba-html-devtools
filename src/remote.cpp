#include <winsock2.h>
#include <ws2tcpip.h>
#include <yurba/html/devtools/remote.h>
#include <yurba/html/json.h>
#include <yurba/html/codec.h>
#include <yurba/display/image.h>
#include <bcrypt.h>
#include <algorithm>
#include <condition_variable>
#include <thread>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace yurba::html::devtools
{
	std::string base64(const void* data, size_t size)
	{
		return html::codec::base64_encode(std::string_view((const char*) data, size));
	}

	bool encode_png(const void* bgra, int width, int height, int stride, std::string& png)
	{
		if(width <= 0 || height <= 0) return false;

		return yurba::display::encode_image(bgra, width, height, stride, yurba::display::pixel_format::pbgra8,
		                                    yurba::display::image_container::png, png);
	}

	namespace remote
	{
		namespace
		{
			struct conn : std::enable_shared_from_this<conn>
			{
					SOCKET s = INVALID_SOCKET;
					std::mutex lock;
					std::condition_variable cv;
					std::deque<std::string> out;
					bool done = false;
					std::thread writer; // so page threads never wait on the socket
					std::shared_ptr<session> sess;

					void queue(std::string frame)
					{
						{
							std::lock_guard<std::mutex> guard(lock);
							if(done) return;
							out.push_back(std::move(frame));
						}
						cv.notify_one();
					}

					void send_frame(int opcode, const std::string& payload)
					{
						std::string f;
						f += (char) (0x80 | opcode);

						size_t n = payload.size();
						if(n < 126)
						{
							f += (char) n;
						}
						else if(n < 65536)
						{
							f += (char) 126;
							f += (char) (n >> 8);
							f += (char) n;
						}
						else
						{
							f += (char) 127;
							for(int i = 7; i >= 0; i--)
								f += (char) ((unsigned long long) n >> (i * 8));
						}

						f += payload;
						queue(std::move(f));
					}

					void send_text(const std::string& text) { send_frame(1, text); }

					void start_writer()
					{
						auto self = shared_from_this();

						writer = std::thread(
							[self]
							{
								for(;;)
								{
									std::string frame;
									{
										std::unique_lock<std::mutex> guard(self->lock);
										self->cv.wait(guard, [&] { return self->done || !self->out.empty(); });
										if(self->out.empty()) return;
										frame = std::move(self->out.front());
										self->out.pop_front();
									}

									if(!send_all(self->s, frame.data(), frame.size())) return;
								}
							});
					}

					// queued frames are still sent
					void finish()
					{
						{
							std::lock_guard<std::mutex> guard(lock);
							done = true;
						}
						cv.notify_one();
						if(writer.joinable()) writer.join();
					}

					static bool send_all(SOCKET s, const char* p, size_t n)
					{
						while(n)
						{
							int k = ::send(s, p, (int) std::min<size_t>(n, 1 << 20), 0);
							if(k <= 0) return false;
							p += k;
							n -= k;
						}
						return true;
					}
			};

			struct server
			{
					std::mutex lock;
					SOCKET listener = INVALID_SOCKET;
					int port = 0;
					std::shared_ptr<provider> prov;
					std::vector<std::weak_ptr<conn>> conns;
			};

			// leaked: connection threads may outlive static destructors
			server& srv()
			{
				static server* s = new server();
				return *s;
			}

			std::shared_ptr<provider> current_provider()
			{
				std::lock_guard<std::mutex> guard(srv().lock);
				return srv().prov;
			}

			bool recv_exact(SOCKET s, char* p, size_t n)
			{
				while(n)
				{
					int k = ::recv(s, p, (int) std::min<size_t>(n, 1 << 20), 0);
					if(k <= 0) return false;
					p += k;
					n -= k;
				}
				return true;
			}

			std::string lower(std::string s)
			{
				for(char& c : s)
					c = (char) tolower((unsigned char) c);
				return s;
			}

			std::string trim(const std::string& s)
			{
				return std::string(html::codec::trim(s));
			}

			std::string url_decode(const std::string& s)
			{
				return html::codec::percent_decode(s);
			}

			bool sha1(const std::string& in, unsigned char out[20])
			{
				return BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA1_ALG_HANDLE, nullptr, 0, (PUCHAR) in.data(), (ULONG) in.size(), out, 20));
			}

			std::string ws_url(const std::string& path)
			{
				return "ws://127.0.0.1:" + std::to_string(srv().port) + path;
			}

			void write_target(json::writer& w, const target& t)
			{
				w.begin_object().prop("id", t.id).prop("type", t.type).prop("title", t.title).prop("url", t.url);
				w.prop("description", "").prop("webSocketDebuggerUrl", ws_url("/devtools/page/" + t.id));
				w.end_object();
			}

			void http_reply(SOCKET s, int status, const std::string& body, const char* type = "application/json; charset=UTF-8")
			{
				const char* text = status == 200   ? "OK"
				                   : status == 403 ? "Forbidden"
				                   : status == 404 ? "Not Found"
				                   : status == 405 ? "Method Not Allowed"
				                                   : "Bad Request";

				std::string r = "HTTP/1.1 " + std::to_string(status) + " " + text + "\r\nContent-Type: " + type +
				                "\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;

				conn::send_all(s, r.data(), r.size());
			}

			std::string browser_call(const std::string& method, const json::value& p, std::string& error, bool& quit)
			{
				auto prov = current_provider();
				if(!prov)
				{
					error = "The server is stopping";
					return std::string();
				}

				if(method == "Browser.getVersion")
				{
					json::writer w;
					w.begin_object().prop("protocolVersion", "1.3").prop("product", prov->product());
					w.prop("revision", "").prop("userAgent", "").prop("jsVersion", "").end_object();
					return w.take();
				}

				if(method == "Target.getTargets")
				{
					json::writer w;
					w.begin_object().key("targetInfos").begin_array();
					for(const target& t : prov->targets())
					{
						w.begin_object().prop("targetId", t.id).prop("type", t.type).prop("title", t.title);
						w.prop("url", t.url).prop("attached", false).end_object();
					}
					w.end_array().end_object();
					return w.take();
				}

				if(method == "Target.createTarget")
				{
					std::string id = prov->open(p["url"].str("about:blank"));
					if(id.empty())
					{
						error = "This program can't open pages";
						return std::string();
					}
					return "{\"targetId\":" + json::quote(id) + "}";
				}

				if(method == "Target.activateTarget")
				{
					if(!prov->activate(p["targetId"].str()))
					{
						error = "No target with the given id found";
						return std::string();
					}
					return "{}";
				}

				if(method == "Target.closeTarget")
				{
					bool ok = prov->close(p["targetId"].str());
					return std::string("{\"success\":") + (ok ? "true" : "false") + "}";
				}

				if(method == "Browser.close")
				{
					quit = true;
					return "{}";
				}

				error = "Unknown method " + method;
				return std::string();
			}

			struct ws_frame
			{
					bool fin = false;
					int op = 0;
					std::string payload;
			};

			// pending: bytes of the message received so far; false when the connection is over or the message is too big
			bool read_frame(SOCKET s, size_t pending, ws_frame& frame)
			{
				// a 32-bit process can't count on finding 256 MB in one piece
				const unsigned long long max_message = (sizeof(void*) == 4 ? 32ull : 256ull) * 1024 * 1024;

				unsigned char h[2];
				if(!recv_exact(s, (char*) h, 2)) return false;

				frame.fin = (h[0] & 0x80) != 0;
				frame.op = h[0] & 0x0F;
				bool masked = (h[1] & 0x80) != 0;
				unsigned long long len = h[1] & 0x7F;

				if(len == 126)
				{
					unsigned char e[2];
					if(!recv_exact(s, (char*) e, 2)) return false;
					len = (e[0] << 8) | e[1];
				}
				else if(len == 127)
				{
					unsigned char e[8];
					if(!recv_exact(s, (char*) e, 8)) return false;
					len = 0;
					for(int i = 0; i < 8; i++)
						len = (len << 8) | e[i];
				}

				if(len > max_message || pending + len > max_message) return false;

				unsigned char mask[4] = {0, 0, 0, 0};
				if(masked && !recv_exact(s, (char*) mask, 4)) return false;

				std::string payload((size_t) len, '\0');
				if(len && !recv_exact(s, &payload[0], (size_t) len)) return false;

				if(masked)
				{
					for(size_t i = 0; i < payload.size(); i++)
						payload[i] ^= mask[i & 3];
				}

				frame.payload = std::move(payload);
				return true;
			}

			std::string browser_reply(const std::string& text, bool& quit)
			{
				json::value msg = json::parse(text);
				std::string error;
				std::string result = browser_call(msg["method"].str(), msg["params"], error, quit);

				std::string reply = "{\"id\":" + std::to_string(msg["id"].integer());

				if(!error.empty())
					reply += ",\"error\":{\"code\":-32601,\"message\":" + json::quote(error) + "}";
				else
					reply += ",\"result\":" + (result.empty() ? std::string("{}") : result);

				reply += '}';
				return reply;
			}

			void ws_loop(const std::shared_ptr<conn>& c, const std::string& page_id)
			{
				std::string message;
				int message_op = 0;

				for(;;)
				{
					ws_frame frame;
					if(!read_frame(c->s, message.size(), frame)) break;

					if(frame.op == 8)
					{
						c->send_frame(8, frame.payload.substr(0, 2));
						break;
					}

					if(frame.op == 9)
					{
						c->send_frame(10, frame.payload);
						continue;
					}

					if(frame.op == 10) continue;

					if(frame.op == 1 || frame.op == 2)
					{
						message = std::move(frame.payload);
						message_op = frame.op;
					}
					else if(frame.op == 0 && message_op)
					{
						message += frame.payload;
					}
					else
					{
						continue;
					}

					if(!frame.fin) continue;

					message_op = 0;
					std::string text = std::move(message);
					message.clear();

					if(!page_id.empty())
					{
						if(c->sess) c->sess->to_target(text);
						continue;
					}

					bool quit = false;
					c->send_text(browser_reply(text, quit));

					if(quit)
					{
						c->finish();
						if(auto prov = current_provider()) prov->quit();
						return;
					}
				}
			}

			bool read_head(SOCKET s, std::string& head)
			{
				char buf[4096];
				while(!head.contains("\r\n\r\n"))
				{
					if(head.size() > 64 * 1024) return false;
					int k = ::recv(s, buf, sizeof(buf), 0);
					if(k <= 0) return false;
					head.append(buf, k);
				}

				head.resize(head.find("\r\n\r\n"));
				return true;
			}

			std::map<std::string, std::string> parse_headers(const std::string& head)
			{
				std::map<std::string, std::string> headers;
				for(size_t pos = head.find("\r\n"); pos != std::string::npos && pos < head.size();)
				{
					size_t next = head.find("\r\n", pos + 2);
					std::string line = head.substr(pos + 2, next == std::string::npos ? std::string::npos : next - pos - 2);

					size_t colon = line.find(':');
					if(colon != std::string::npos) headers[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));

					pos = next;
				}
				return headers;
			}

			// against DNS rebinding
			bool is_local_host(const std::string& host_header)
			{
				std::string h = lower(host_header);
				if(!h.empty() && h[0] == '[')
					h = h.substr(0, h.find(']') + 1);
				else
					h = h.substr(0, h.find(':'));

				return h == "127.0.0.1" || h == "localhost" || h == "[::1]";
			}

			void serve_websocket(const std::shared_ptr<conn>& c, const std::string& path, std::map<std::string, std::string>& headers,
			                     const std::shared_ptr<provider>& prov)
			{
				// a page's WebSocket always carries Origin, a program's doesn't
				if(headers.contains("origin"))
				{
					return http_reply(c->s, 403,
					                  "Rejected a WebSocket connection from origin " + headers["origin"] +
					                      ": remote debugging is for programs, not pages.",
					                  "text/plain; charset=UTF-8");
				}

				std::string page_id;
				if(path.starts_with("/devtools/page/"))
					page_id = path.substr(15);
				else if(path != "/devtools/browser")
					return http_reply(c->s, 404, "No such target", "text/plain");

				session::ends e;
				if(!page_id.empty() && !prov->target_ends(page_id, e))
				{
					return http_reply(c->s, 404, "No such target id: " + page_id, "text/plain");
				}

				unsigned char digest[20];
				if(!sha1(headers["sec-websocket-key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", digest))
				{
					return http_reply(c->s, 400, "Bad request", "text/plain");
				}

				std::string reply = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
				                    "Sec-WebSocket-Accept: " +
				                    base64(digest, 20) + "\r\n\r\n";
				if(!conn::send_all(c->s, reply.data(), reply.size())) return;

				c->start_writer();
				if(!page_id.empty())
				{
					std::weak_ptr<conn> wc = c;
					e.post_frontend = [](std::function<void()> fn)
					{
						fn();
					};
					e.set_frontend = [](std::weak_ptr<session>) {};
					e.deliver = [wc](const std::string& json)
					{
						if(auto cc = wc.lock()) cc->send_text(json);
					};
					c->sess = std::make_shared<session>(std::move(e));
					c->sess->start();
					// the backend sends events only after DevTools.attach
					c->sess->to_target("{\"id\":0,\"method\":\"DevTools.attach\",\"params\":{\"automation\":true}}");
				}

				ws_loop(c, page_id);

				if(c->sess) c->sess->close();
				c->sess.reset();
				c->finish();
			}

			void serve_http(const std::shared_ptr<conn>& c, const std::string& method, std::string path,
			                const std::shared_ptr<provider>& prov)
			{
				std::string query;
				size_t q = path.find('?');
				if(q != std::string::npos)
				{
					query = path.substr(q + 1);
					path.resize(q);
				}

				if(path == "/json/version")
				{
					json::writer w;
					w.begin_object().prop("Browser", prov->product()).prop("Protocol-Version", "1.3");
					w.prop("User-Agent", "").prop("webSocketDebuggerUrl", ws_url("/devtools/browser")).end_object();
					return http_reply(c->s, 200, w.take());
				}

				if(path == "/json" || path == "/json/list")
				{
					json::writer w;
					w.begin_array();
					for(const target& t : prov->targets())
						write_target(w, t);
					w.end_array();
					return http_reply(c->s, 200, w.take());
				}

				// PUT only: any page can send a GET here, but a cross-site PUT needs a preflight
				bool is_put = method == "PUT";
				if(path == "/json/new" || path.starts_with("/json/close/"))
				{
					if(!is_put) return http_reply(c->s, 405, "Use PUT", "text/plain");
				}

				if(path == "/json/new")
				{
					std::string url = query.empty() ? std::string("about:blank") : url_decode(query);
					std::string id = prov->open(url);
					if(id.empty()) return http_reply(c->s, 400, "This program can't open pages", "text/plain");

					target t;
					t.id = id;
					t.url = url;

					for(const target& known : prov->targets())
					{
						if(known.id == id) t = known;
					}

					json::writer w;
					write_target(w, t);
					return http_reply(c->s, 200, w.take());
				}

				if(path.starts_with("/json/close/"))
				{
					return prov->close(path.substr(12)) ? http_reply(c->s, 200, "Target is closing", "text/plain")
					                                    : http_reply(c->s, 404, "No such target id", "text/plain");
				}

				if(path.starts_with("/json/activate/"))
				{
					return prov->activate(path.substr(15)) ? http_reply(c->s, 200, "Target activated", "text/plain")
					                                       : http_reply(c->s, 404, "No such target id", "text/plain");
				}

				http_reply(c->s, 404, "Unknown path " + path, "text/plain");
			}

			void serve(std::shared_ptr<conn> c)
			{
				std::string head;
				if(!read_head(c->s, head)) return;

				std::string request = head.substr(0, head.find("\r\n"));
				std::map<std::string, std::string> headers = parse_headers(head);

				size_t sp1 = request.find(' ');
				size_t sp2 = request.rfind(' ');
				if(sp1 == std::string::npos || sp2 <= sp1) return http_reply(c->s, 400, "Bad request");

				std::string method = request.substr(0, sp1);
				std::string path = request.substr(sp1 + 1, sp2 - sp1 - 1);

				auto host = headers.find("host");
				if(host != headers.end() && !is_local_host(host->second))
				{
					return http_reply(c->s, 403, "Host header is specified and is not an IP address or localhost.",
					                  "text/plain; charset=UTF-8");
				}

				auto prov = current_provider();
				if(!prov) return;

				if(lower(headers["upgrade"]) == "websocket")
					serve_websocket(c, path, headers, prov);
				else
					serve_http(c, method, path, prov);
			}

			void accept_loop(SOCKET listener)
			{
				for(;;)
				{
					SOCKET s = ::accept(listener, nullptr, nullptr);
					if(s == INVALID_SOCKET)
					{
						{
							std::lock_guard<std::mutex> guard(srv().lock);
							if(srv().listener != listener) return; // stop() closed it
						}
						Sleep(10); // a reset connection or out of handles: keep listening
						continue;
					}

					BOOL nodelay = TRUE;
					setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*) &nodelay, sizeof(nodelay));

					auto c = std::make_shared<conn>();
					c->s = s;

					{
						std::lock_guard<std::mutex> guard(srv().lock);
						auto& list = srv().conns;
						std::erase_if(list, [](const std::weak_ptr<conn>& w) { return w.expired(); });
						list.push_back(c);
					}

					std::thread(
						[c]
						{
							serve(c);
							c->finish();

							// under the lock, so stop() never shuts a closed and reused handle
							std::lock_guard<std::mutex> guard(srv().lock);
							shutdown(c->s, SD_BOTH);
							closesocket(c->s);
							c->s = INVALID_SOCKET;
						})
						.detach();
				}
			}
		} // namespace

		int start(int port, std::shared_ptr<provider> p, std::string* error)
		{
			server& sv = srv();
			std::lock_guard<std::mutex> guard(sv.lock);
			if(sv.listener != INVALID_SOCKET) return sv.port;
			auto fail = [&](const char* what, int code)
			{
				if(error) *error = std::string(what) + " failed (" + std::to_string(code) + ")";
				return 0;
			};

			WSADATA wsa;
			if(int code = WSAStartup(MAKEWORD(2, 2), &wsa)) return fail("WSAStartup", code);

			SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
			if(s == INVALID_SOCKET) return fail("socket", WSAGetLastError());

			sockaddr_in addr = {};
			addr.sin_family = AF_INET;
			addr.sin_port = htons((u_short) port);
			addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

			// no SO_REUSEADDR: on Windows it would let a second program take the same port
			if(::bind(s, (sockaddr*) &addr, sizeof(addr)) || ::listen(s, 16))
			{
				int code = fail("bind", WSAGetLastError());
				closesocket(s);
				return code;
			}

			int len = sizeof(addr);
			getsockname(s, (sockaddr*) &addr, &len);

			sv.listener = s;
			sv.port = ntohs(addr.sin_port);
			sv.prov = std::move(p);
			std::thread([s] { accept_loop(s); }).detach();

			// clients that passed port 0 read the port from this line
			HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
			if(err && err != INVALID_HANDLE_VALUE)
			{
				std::string line = "DevTools listening on " + ws_url("/devtools/browser") + "\n";
				DWORD written = 0;
				WriteFile(err, line.data(), (DWORD) line.size(), &written, nullptr);
			}

			return sv.port;
		}

		void stop()
		{
			server& sv = srv();
			std::lock_guard<std::mutex> guard(sv.lock);
			if(sv.listener == INVALID_SOCKET) return;

			closesocket(sv.listener);
			sv.listener = INVALID_SOCKET;
			sv.port = 0;

			for(auto& w : sv.conns)
			{
				auto c = w.lock();
				if(c && c->s != INVALID_SOCKET) shutdown(c->s, SD_BOTH);
			}

			sv.conns.clear();
		}

		int port()
		{
			std::lock_guard<std::mutex> guard(srv().lock);
			return srv().port;
		}

		int port_from_command_line(const wchar_t* cmd)
		{
			if(!cmd) return -1;

			static const wchar_t flag[] = L"--remote-debugging-port";
			const wchar_t* p = wcsstr(cmd, flag);
			if(!p) return -1;

			p += wcslen(flag);
			if(*p != L'=' && *p != L' ') return -1;

			while(*p == L'=' || *p == L' ' || *p == L'"')
				p++;

			if(*p < L'0' || *p > L'9') return -1;
			return (int) wcstol(p, nullptr, 10);
		}
	} // namespace remote
} // namespace yurba::html::devtools
