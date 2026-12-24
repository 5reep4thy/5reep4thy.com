#pragma once

#include "server.h"

#include <optional>
#include <semaphore>
#include <string>

// "Continue with Google", by the OpenID Connect authorization code flow with PKCE.
// It only finds out who the visitor is; AccountsApi decides whether they may come in.
class GoogleSignIn {
public:
    struct Settings {
        std::string client_id, client_secret;
        std::string origin;  // the site's public address, such as https://example.com
        unsigned short test_port = 0;  // tests only: use a stand-in for Google on this computer
    };
    struct Identity {
        std::string id;     // never changes, unlike the email
        std::string email;  // checked by Google, in lower case
    };
    struct Result {
        std::optional<Identity> identity;
        std::string problem;  // why there is none: "cancelled" or "failed"
    };

    explicit GoogleSignIn(Settings settings);

    // Google sends people back to one address only, so this works only there.
    bool available(const RequestHeader& req) const;
    Response start(const RequestHeader& req) const;  // sends the browser to Google
    Result finish(const RequestHeader& req);         // the browser came back
    std::string forget_cookie(const RequestHeader& req) const;

private:
    std::string cookie(const RequestHeader& req, const std::string& value, int seconds) const;
    std::string exchange(const std::string& form) const;  // the body of Google's answer

    const Settings settings_;
    std::counting_semaphore<2> asking_{2};  // each one holds a thread while Google answers
};
