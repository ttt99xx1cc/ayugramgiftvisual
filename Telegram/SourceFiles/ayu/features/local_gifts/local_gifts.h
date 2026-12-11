#pragma once

#include "core/credits_amount.h"
#include "data/data_star_gift.h"

class DocumentData;
class PeerData;

namespace Data {
struct CreditsHistoryEntry;
} // namespace Data

namespace Main {
class Session;
} // namespace Main

namespace Ayu::LocalGifts {

struct BackdropPreset {
	QString name;
	QColor centerColor;
	QColor edgeColor;
	QColor patternColor;
	QColor textColor;
	int id = 0;
	int rarityPermille = 50;
};

struct GiftDraft {
	not_null<PeerData*> recipient;
	QString title;
	not_null<DocumentData*> modelDocument;
	DocumentData *patternDocument = nullptr;
	BackdropPreset backdrop;
	Data::UniqueGiftRarity rarity = Data::UniqueGiftRarity::Rare;
	int number = 0;
	TextWithEntities message;
	CreditsAmount price;
	bool anonymous = false;
	bool saveToProfile = true;
	std::shared_ptr<Data::UniqueGift> existingUnique;
	uint64 sourceGiftId = 0;
	PeerData *releasedBy = nullptr;
	int limitedCount = 0;
	int limitedLeft = 0;
};

struct SendResult {
	bool ok = false;
	QString error;
	Data::SavedStarGiftId manageId;
	std::optional<Data::SavedStarGift> savedGift;
	std::shared_ptr<Data::UniqueGift> unique;
};

struct GiftUpdateEvent {
	PeerId peerId = 0;
	Data::SavedStarGiftId manageId;
};

[[nodiscard]] bool IsRussianLocale();
[[nodiscard]] QString Tr(const QString &ru, const QString &en);

[[nodiscard]] CreditsAmount LocalStars(not_null<Main::Session*> session);
[[nodiscard]] CreditsAmount LocalTon(not_null<Main::Session*> session);
[[nodiscard]] int64 LocalStarsRaw(not_null<Main::Session*> session);
[[nodiscard]] int64 LocalTonNanoRaw(not_null<Main::Session*> session);

void AddLocalStars(not_null<Main::Session*> session, int64 amount);
void AddLocalTonNano(not_null<Main::Session*> session, int64 nanoAmount);
void SetLocalStars(not_null<Main::Session*> session, int64 amount);
void SetLocalTonNano(not_null<Main::Session*> session, int64 nanoAmount);
[[nodiscard]] rpl::producer<> BalanceUpdates(not_null<Main::Session*> session);
void ResetSessionCache(not_null<Main::Session*> session);

[[nodiscard]] const std::vector<BackdropPreset> &BackdropPresets();
[[nodiscard]] QString RarityLabel(Data::UniqueGiftRarity rarity);
[[nodiscard]] DocumentData *ResolvePatternDocument(
	not_null<Main::Session*> session,
	not_null<DocumentData*> modelDocument);
[[nodiscard]] std::shared_ptr<Data::UniqueGift> BuildUniqueGift(
	not_null<Main::Session*> session,
	const GiftDraft &draft,
	int resolvedNumber,
	PeerId fromPeerId);

[[nodiscard]] SendResult SendVisualGift(
	not_null<Main::Session*> session,
	const GiftDraft &draft);

[[nodiscard]] bool IsLocalGift(
	not_null<Main::Session*> session,
	const Data::SavedStarGiftId &id);
[[nodiscard]] Data::SavedStarGiftId FindEntryGiftId(
	not_null<Main::Session*> session,
	const Data::CreditsHistoryEntry &entry);
[[nodiscard]] std::optional<Data::SavedStarGift> FindSavedGift(
	not_null<Main::Session*> session,
	not_null<PeerData*> owner,
	const Data::SavedStarGiftId &id);
[[nodiscard]] std::vector<Data::SavedStarGift> SavedGiftsForPeer(
	not_null<PeerData*> peer,
	bool includeHidden = true);
[[nodiscard]] int VisibleCountForPeer(not_null<PeerData*> peer);
[[nodiscard]] int TotalCountForPeer(not_null<PeerData*> peer);

[[nodiscard]] bool TogglePinned(
	not_null<Main::Session*> session,
	not_null<PeerData*> owner,
	const Data::SavedStarGiftId &id);
[[nodiscard]] bool ToggleSaved(
	not_null<Main::Session*> session,
	not_null<PeerData*> owner,
	const Data::SavedStarGiftId &id,
	bool save);
[[nodiscard]] bool TransferLocalGift(
	not_null<Main::Session*> session,
	not_null<PeerData*> currentOwner,
	not_null<PeerData*> recipient,
	const Data::SavedStarGiftId &id);
[[nodiscard]] bool RemoveLocalGift(
	not_null<Main::Session*> session,
	not_null<PeerData*> owner,
	const Data::SavedStarGiftId &id,
	bool refundStars = false);

[[nodiscard]] rpl::producer<GiftUpdateEvent> GiftUpdates(
	not_null<Main::Session*> session);

} // namespace Ayu::LocalGifts
