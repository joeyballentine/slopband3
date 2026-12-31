#pragma once
#include <memory>
#include <string>
#include <string_view>
#include "tls_server.h"

// Phones as microphones, joined to the web server and the game: web/sing.html
// on a phone picks a vocal part and sends its microphone here, and
// phone_mics.h feeds it to one of the game's mic slots, whose own pitch
// detection scores it. The phone sends each few milliseconds of audio as a
// POST, and every answer says where the song is, which is what the page scrolls
// by. Any thread.

namespace band3::phone_mics {

// with the web server, listening on `address` (http_address)
void Start(const std::string& address);
void Stop();

// why phones can't sing here, for the page; empty when they can
std::string Unavailable();
// what a phone's HTTPS connections go through; null while Unavailable
std::shared_ptr<net::tls::Server> Tls();

// POST /sing/api {"do": "state" | "join" | "leave", ...}'s reply
std::string Api(std::string_view body);
// POST /sing/audio?token=&at=&delay=, its body 16-bit little-endian samples
std::string Audio(std::string_view target, std::string_view samples);
// whether any phone is
bool Singing();
// the party's host can turn it off (Phones::Allow)
void Allow(bool allowed);
// often: lets go of the phones that have gone
void Tick();

// How much later than a voice on this PC's microphones the phones' reach the
// game, in ms: 0 while one named in usb_mic_devices feeds it too, as the game
// judges the singers together. For the hook that takes it off the time a note
// is judged at.
double LatenessMs();
// what the game's calibration adds to the song's clock to judge vocals, in ms
void NoteSyncOffset(double ms);

}
