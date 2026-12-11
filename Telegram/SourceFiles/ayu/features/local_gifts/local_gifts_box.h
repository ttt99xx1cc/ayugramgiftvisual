#pragma once

#include <optional>

class PeerData;

namespace Data {
struct StarGift;
} // namespace Data

namespace Window {
class SessionController;
} // namespace Window

namespace Ayu::LocalGifts {

void ShowLocalBalanceBox(
	not_null<Window::SessionController*> controller,
	bool startWithTon = false);

void ShowLocalNftSendBox(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> recipient,
	const std::optional<Data::StarGift> &initialGift = std::nullopt);

void ShowLocalGiftRecipientChooser(
	not_null<Window::SessionController*> controller);

} // namespace Ayu::LocalGifts
