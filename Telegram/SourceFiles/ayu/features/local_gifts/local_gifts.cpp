#include "ayu/features/local_gifts/local_gifts.h"

#include "ayu/ayu_settings.h"
#include "ayu/libs/json.hpp"
#include "ayu/libs/json_ext.hpp"
#include "base/unixtime.h"
#include "chat_helpers/stickers_gift_box_pack.h"
#include "core/version.h"
#include "data/components/credits.h"
#include "data/components/recent_shared_media_gifts.h"
#include "data/data_changes.h"
#include "data/data_credits.h"
#include "data/data_document.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_helpers.h"
#include "lang/lang_instance.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings.h"
#include "storage/serialize_document.h"
#include "ui/text/text_utilities.h"

#include <QtCore/QBuffer>
#include <QtCore/QDataStream>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QIODevice>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>

namespace Ayu::LocalGifts {
namespace {

constexpr auto kLocalUserGiftIdBase = -900'000'000'000LL;
constexpr auto kLocalChatGiftIdBase = 900'000'000'000ULL;
constexpr auto kMaxStarsBalance = 1'000'000'000LL;
constexpr auto kMaxTonNanoBalance = 1'000'000LL * CreditsAmount::kOneStarInNano;

struct StoredGiftRecord {
	int64 seq = 0;
	uint64 ownerPeerId = 0;
	uint64 fromPeerId = 0;
	TimeId date = 0;
	int64 priceStars = 0;
	int64 priceTonNano = 0;
	int number = 1;
	uint64 sourceGiftId = 0;
	uint64 releasedByPeerId = 0;
	int limitedCount = 0;
	int limitedLeft = 0;
	bool pinned = false;
	bool hidden = false;
	bool anonymous = false;
	QString title;
	QString slug;
	QString messageText;
	QString modelName;
	int modelRarity = int(Data::UniqueGiftRarity::Rare);
	QString patternName;
	int patternRarity = 12;
	QString backdropName;
	int backdropId = 1;
	int backdropRarity = 50;
	uint32 centerColor = 0;
	uint32 edgeColor = 0;
	uint32 patternColor = 0;
	uint32 textColor = 0;
	int32 docStreamVersion = AppVersion;
	QByteArray modelDocBytes;
	QByteArray patternDocBytes;
};

struct AccountState {
	not_null<Main::Session*> session;
	uint64 accountKey = 0;
	int64 localStars = 0;
	int64 localTonNano = 0;
	int64 nextSeq = 1;
	std::vector<StoredGiftRecord> gifts;
	rpl::event_stream<> balanceUpdates;
	rpl::event_stream<GiftUpdateEvent> giftUpdates;
};

base::flat_map<uint64, std::unique_ptr<AccountState>> &SessionStates() {
	static auto map = base::flat_map<uint64, std::unique_ptr<AccountState>>();
	return map;
}

[[nodiscard]] QString StorageFilePath() {
	return cWorkingDir() + u"tdata/ayu_local_gifts.json"_q;
}

[[nodiscard]] nlohmann::json ReadRootJson() {
	auto file = QFile(StorageFilePath());
	if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
		return nlohmann::json::object();
	}
	try {
		const auto bytes = file.readAll();
		if (bytes.trimmed().isEmpty()) {
			return nlohmann::json::object();
		}
		auto parsed = nlohmann::json::parse(bytes.begin(), bytes.end());
		if (parsed.is_object()) {
			return parsed;
		}
	} catch (...) {
	}
	return nlohmann::json::object();
}

void WriteRootJson(const nlohmann::json &root) {
	const auto path = StorageFilePath();
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly)) {
		return;
	}
	const auto dumped = root.dump(2);
	file.write(dumped.data(), qint64(dumped.size()));
	file.commit();
}

[[nodiscard]] QByteArray SerializeDocumentBytes(DocumentData *document) {
	if (!document) {
		return {};
	}
	auto bytes = QByteArray();
	{
		auto buffer = QBuffer(&bytes);
		buffer.open(QIODevice::WriteOnly);
		auto stream = QDataStream(&buffer);
		stream.setVersion(QDataStream::Qt_5_1);
		Serialize::Document::writeToStream(stream, document);
	}
	return bytes;
}

[[nodiscard]] DocumentData *DeserializeDocumentBytes(
		not_null<Main::Session*> session,
		const QByteArray &bytes,
		int32 streamVersion) {
	if (bytes.isEmpty()) {
		return nullptr;
	}
	auto copy = bytes;
	auto buffer = QBuffer(&copy);
	buffer.open(QIODevice::ReadOnly);
	auto stream = QDataStream(&buffer);
	stream.setVersion(QDataStream::Qt_5_1);
	return Serialize::Document::readFromStream(
		session,
		streamVersion ? streamVersion : int32(AppVersion),
		stream);
}

[[nodiscard]] QString SanitizeSlug(const QString &title) {
	auto slug = title.toLower();
	slug.replace(QRegularExpression(u"[^a-z0-9]+"_q), u"-"_q);
	slug.remove(QRegularExpression(u"^-+|-+$"_q));
	return slug.isEmpty() ? u"gift"_q : slug;
}

[[nodiscard]] Data::SavedStarGiftId MakeManageId(
		not_null<PeerData*> owner,
		int64 seq) {
	return owner->isUser()
		? Data::SavedStarGiftId::User(MsgId(kLocalUserGiftIdBase - seq))
		: Data::SavedStarGiftId::Chat(owner, kLocalChatGiftIdBase + uint64(seq));
}

[[nodiscard]] int64 SeqFromManageId(const Data::SavedStarGiftId &id) {
	if (!id) {
		return 0;
	}
	if (id.isUser()) {
		const auto bare = id.userMessageId().bare;
		return (bare < kLocalUserGiftIdBase)
			? (kLocalUserGiftIdBase - bare)
			: 0;
	}
	const auto chatSaved = id.chatSavedId();
	return (chatSaved > kLocalChatGiftIdBase)
		? int64(chatSaved - kLocalChatGiftIdBase)
		: 0;
}

[[nodiscard]] DocumentData *FindFallbackSticker(
		not_null<Main::Session*> session,
		DocumentData *avoid = nullptr) {
	auto &packs = session->giftBoxStickersPacks();
	const DocumentData *candidates[] = {
		packs.lookup(3),
		packs.lookup(6),
		packs.lookup(12),
		packs.lookup(1),
		packs.lookup(24),
		packs.tonLookup(0),
		packs.tonLookup(10),
		packs.tonLookup(50),
	};
	for (const auto *candidate : candidates) {
		if (candidate && candidate != avoid) {
			return const_cast<DocumentData*>(candidate);
		}
	}
	for (const auto *candidate : candidates) {
		if (candidate) {
			return const_cast<DocumentData*>(candidate);
		}
	}
	return avoid;
}

[[nodiscard]] nlohmann::json RecordToJson(const StoredGiftRecord &record) {
	return nlohmann::json{
		{ "seq", record.seq },
		{ "ownerPeerId", record.ownerPeerId },
		{ "fromPeerId", record.fromPeerId },
		{ "date", record.date },
		{ "priceStars", record.priceStars },
		{ "priceTonNano", record.priceTonNano },
		{ "number", record.number },
		{ "sourceGiftId", record.sourceGiftId },
		{ "releasedByPeerId", record.releasedByPeerId },
		{ "limitedCount", record.limitedCount },
		{ "limitedLeft", record.limitedLeft },
		{ "pinned", record.pinned },
		{ "hidden", record.hidden },
		{ "anonymous", record.anonymous },
		{ "title", record.title.toStdString() },
		{ "slug", record.slug.toStdString() },
		{ "message", record.messageText.toStdString() },
		{ "modelName", record.modelName.toStdString() },
		{ "modelRarity", record.modelRarity },
		{ "patternName", record.patternName.toStdString() },
		{ "patternRarity", record.patternRarity },
		{ "backdropName", record.backdropName.toStdString() },
		{ "backdropId", record.backdropId },
		{ "backdropRarity", record.backdropRarity },
		{ "centerColor", record.centerColor },
		{ "edgeColor", record.edgeColor },
		{ "patternColor", record.patternColor },
		{ "textColor", record.textColor },
		{ "docStreamVersion", record.docStreamVersion },
		{ "modelDoc", record.modelDocBytes.toBase64().toStdString() },
		{ "patternDoc", record.patternDocBytes.toBase64().toStdString() },
	};
}

[[nodiscard]] StoredGiftRecord RecordFromJson(const nlohmann::json &j) {
	auto record = StoredGiftRecord();
	record.seq = j.value("seq", int64(0));
	record.ownerPeerId = j.value("ownerPeerId", uint64(0));
	record.fromPeerId = j.value("fromPeerId", uint64(0));
	record.date = j.value("date", TimeId(0));
	record.priceStars = j.value("priceStars", int64(0));
	record.priceTonNano = j.value("priceTonNano", int64(0));
	record.number = j.value("number", 1);
	record.sourceGiftId = j.value("sourceGiftId", uint64(0));
	record.releasedByPeerId = j.value("releasedByPeerId", uint64(0));
	record.limitedCount = j.value("limitedCount", 0);
	record.limitedLeft = j.value("limitedLeft", 0);
	record.pinned = j.value("pinned", false);
	record.hidden = j.value("hidden", false);
	record.anonymous = j.value("anonymous", false);
	record.title = QString::fromStdString(j.value("title", std::string()));
	record.slug = QString::fromStdString(j.value("slug", std::string()));
	record.messageText = QString::fromStdString(j.value("message", std::string()));
	record.modelName = QString::fromStdString(j.value("modelName", std::string()));
	record.modelRarity = j.value("modelRarity", int(Data::UniqueGiftRarity::Rare));
	record.patternName = QString::fromStdString(j.value("patternName", std::string()));
	record.patternRarity = j.value("patternRarity", 12);
	record.backdropName = QString::fromStdString(j.value("backdropName", std::string()));
	record.backdropId = j.value("backdropId", 1);
	record.backdropRarity = j.value("backdropRarity", 50);
	record.centerColor = j.value("centerColor", uint32(0xFF1F2B44U));
	record.edgeColor = j.value("edgeColor", uint32(0xFF0F172AU));
	record.patternColor = j.value("patternColor", uint32(0xFF7DD3FCU));
	record.textColor = j.value("textColor", uint32(0xFFBAE6FDU));
	record.docStreamVersion = j.value("docStreamVersion", int32(AppVersion));
	record.modelDocBytes = QByteArray::fromBase64(
		QByteArray::fromStdString(j.value("modelDoc", std::string())));
	record.patternDocBytes = QByteArray::fromBase64(
		QByteArray::fromStdString(j.value("patternDoc", std::string())));
	return record;
}

void SaveState(const AccountState &state) {
	auto root = ReadRootJson();
	const auto key = std::to_string(state.accountKey);
	auto giftsJson = nlohmann::json::array();
	for (const auto &record : state.gifts) {
		giftsJson.push_back(RecordToJson(record));
	}
	root[key] = nlohmann::json{
		{ "localStars", state.localStars },
		{ "localTonNano", state.localTonNano },
		{ "nextSeq", state.nextSeq },
		{ "gifts", std::move(giftsJson) },
	};
	WriteRootJson(root);
}

AccountState &EnsureState(not_null<Main::Session*> session) {
	const auto key = session->userId().bare;
	auto &states = SessionStates();
	const auto it = states.find(key);
	if (it != states.end() && it->second->session == session) {
		return *it->second;
	}
	auto created = std::make_unique<AccountState>(AccountState{
		.session = session,
		.accountKey = key,
	});
	const auto root = ReadRootJson();
	const auto keyStr = std::to_string(key);
	if (root.contains(keyStr) && root[keyStr].is_object()) {
		const auto &acc = root[keyStr];
		created->localStars = std::clamp<int64>(
			acc.value("localStars", int64(0)),
			0,
			kMaxStarsBalance);
		created->localTonNano = std::clamp<int64>(
			acc.value("localTonNano", int64(0)),
			0,
			kMaxTonNanoBalance);
		created->nextSeq = std::max<int64>(1, acc.value("nextSeq", int64(1)));
		if (acc.contains("gifts") && acc["gifts"].is_array()) {
			for (const auto &item : acc["gifts"]) {
				if (item.is_object()) {
					auto record = RecordFromJson(item);
					if (record.seq > 0 && record.ownerPeerId) {
						created->gifts.push_back(std::move(record));
						created->nextSeq = std::max(created->nextSeq, record.seq + 1);
					}
				}
			}
		}
	}
	const auto raw = created.get();
	states.emplace_or_assign(key, std::move(created));
	return *raw;
}

[[nodiscard]] std::shared_ptr<Data::UniqueGift> MaterializeUniqueGift(
		not_null<Main::Session*> session,
		const StoredGiftRecord &record) {
	auto modelDoc = DeserializeDocumentBytes(
		session,
		record.modelDocBytes,
		record.docStreamVersion);
	if (!modelDoc) {
		modelDoc = FindFallbackSticker(session);
	}
	if (!modelDoc) {
		return nullptr;
	}
	auto patternDoc = DeserializeDocumentBytes(
		session,
		record.patternDocBytes,
		record.docStreamVersion);
	if (!patternDoc) {
		patternDoc = FindFallbackSticker(session, modelDoc);
	}
	if (!patternDoc) {
		patternDoc = modelDoc;
	}
	if (patternDoc != modelDoc) {
		patternDoc->overrideEmojiUsesTextColor(true);
	}
	const auto owner = session->data().peer(PeerId(record.ownerPeerId));
	auto result = std::make_shared<Data::UniqueGift>();
	result->id = Data::CollectibleId(uint64(record.seq) + kLocalChatGiftIdBase);
	result->initialGiftId = record.sourceGiftId;
	result->title = record.title.isEmpty() ? u"AyuGram Collectible"_q : record.title;
	result->slug = record.slug.isEmpty()
		? (SanitizeSlug(result->title) + u"-"_q + QString::number(record.number))
		: record.slug;
	result->ownerId = owner->id;
	result->ownerName = owner->name();
	result->releasedBy = record.releasedByPeerId
		? session->data().peer(PeerId(record.releasedByPeerId)).get()
		: nullptr;
	result->number = std::max(1, record.number);
	result->starsForResale = -1;
	result->nanoTonForResale = -1;
	result->starsForTransfer = -1;
	result->model = Data::UniqueGiftModel{
		{
			record.modelName.isEmpty() ? u"Original"_q : record.modelName,
			record.modelRarity,
		},
		not_null(modelDoc),
	};
	result->pattern = Data::UniqueGiftPattern{
		{
			record.patternName.isEmpty() ? u"Ayu Pattern"_q : record.patternName,
			record.patternRarity,
		},
		not_null(patternDoc),
	};
	result->backdrop = Data::UniqueGiftBackdrop{
		{
			record.backdropName.isEmpty() ? u"Sapphire"_q : record.backdropName,
			record.backdropRarity,
		},
		QColor::fromRgba(record.centerColor),
		QColor::fromRgba(record.edgeColor),
		QColor::fromRgba(record.patternColor),
		QColor::fromRgba(record.textColor),
		record.backdropId,
	};
	result->originalDetails = Data::UniqueGiftOriginalDetails{
		.senderId = record.anonymous ? PeerId(0) : PeerId(record.fromPeerId),
		.recipientId = owner->id,
		.date = record.date,
		.message = TextWithEntities{ record.messageText },
	};
	return result;
}

[[nodiscard]] std::optional<Data::SavedStarGift> MaterializeSavedGift(
		not_null<Main::Session*> session,
		const StoredGiftRecord &record) {
	auto unique = MaterializeUniqueGift(session, record);
	if (!unique) {
		return std::nullopt;
	}
	const auto owner = session->data().peer(PeerId(record.ownerPeerId));
	auto saved = Data::SavedStarGift{
		.info = {
			.id = record.sourceGiftId
				? record.sourceGiftId
				: uint64(record.seq + kLocalChatGiftIdBase),
			.unique = unique,
			.stars = record.priceStars,
			.document = unique->model.document,
			.releasedBy = unique->releasedBy,
			.limitedLeft = record.limitedLeft,
			.limitedCount = record.limitedCount,
			.upgradable = false,
		},
		.manageId = MakeManageId(owner, record.seq),
		.message = TextWithEntities{ record.messageText },
		.fromId = record.anonymous ? PeerId(0) : PeerId(record.fromPeerId),
		.date = record.date,
		.giftNum = unique->number,
		.upgradable = false,
		.anonymous = record.anonymous,
		.pinned = record.pinned,
		.hidden = record.hidden,
		.mine = owner->isSelf(),
	};
	return saved;
}

void NotifyPeerGiftChange(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer,
		const Data::SavedStarGiftId &manageId,
		AccountState &state,
		std::optional<Data::GiftUpdate::Action> action = std::nullopt) {
	session->data().recentSharedMediaGifts().clearLastRequestTime(peer);
	if (action && manageId) {
		session->data().notifyGiftUpdate({
			.id = manageId,
			.action = *action,
		});
	}
	session->changes().peerUpdated(peer, Data::PeerUpdate::Flag::PeerGifts);
	state.giftUpdates.fire({
		.peerId = peer->id,
		.manageId = manageId,
	});
}

void InsertLocalGiftMessage(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer,
		const std::shared_ptr<Data::UniqueGift> &unique,
		const TextWithEntities &messageText,
		bool anonymous,
		bool saved,
		bool transferred,
		int64 starsAmount,
		const Data::SavedStarGiftId &manageId,
		TimeId date) {
	if (!unique) {
		return;
	}
	const auto history = peer->owner().history(peer);
	const auto self = session->user();
	const auto serviceText = peer->isSelf()
		? tr::lng_action_gift_self_subtitle(tr::now, tr::marked)
		: tr::lng_action_gift_unique_sent(tr::now, tr::marked);

	auto giftFields = Data::GiftCode{
		.stargiftId = unique->id,
		.document = unique->model.document.get(),
		.stargiftReleasedBy = unique->releasedBy,
		.unique = unique,
		.message = messageText,
		.messageAuthor = anonymous ? nullptr : self.get(),
		.channel = peer->isChannel() ? peer->asChannel() : nullptr,
		.channelFrom = peer->isChannel() ? self.get() : nullptr,
		.channelSavedId = manageId ? manageId.chatSavedId() : uint64(0),
		.giftTitle = unique->title,
		.realGiftMsgId = (manageId && manageId.isUser())
			? manageId.userMessageId()
			: MsgId(0),
		.giftNum = unique->number,
		.count = starsAmount,
		.type = Data::GiftType::StarGift,
		.transferred = transferred,
		.messageFromUniqueAction = true,
		.anonymous = anonymous,
		.saved = saved,
	};

	const auto channelPost = peer->isChannel() && !peer->isMegagroup();
	const auto flags = MessageFlag::Local
		| MessageFlag::Outgoing
		| MessageFlag::HasFromId
		| (channelPost ? MessageFlag::Post : MessageFlags(0));

	const auto item = history->makeMessage(
		HistoryItemCommonFields{
			.id = history->owner().nextLocalMessageId(),
			.flags = flags,
			.from = session->userPeerId(),
			.date = date,
		},
		PreparedServiceText{ .text = serviceText });
	item->overrideMedia(
		std::make_unique<Data::MediaGiftBox>(
			item,
			item->from(),
			std::move(giftFields)));
	history->addNewLocalMessage(item);
}

} // namespace

bool IsRussianLocale() {
	const auto id = Lang::GetInstance().id();
	const auto base = Lang::GetInstance().baseId();
	return id.startsWith(u"ru"_q) || base.startsWith(u"ru"_q);
}

QString Tr(const QString &ru, const QString &en) {
	return IsRussianLocale() ? ru : en;
}

CreditsAmount LocalStars(not_null<Main::Session*> session) {
	return CreditsAmount(EnsureState(session).localStars);
}

CreditsAmount LocalTon(not_null<Main::Session*> session) {
	return CreditsAmount(
		0,
		EnsureState(session).localTonNano,
		CreditsType::Ton);
}

int64 LocalStarsRaw(not_null<Main::Session*> session) {
	return EnsureState(session).localStars;
}

int64 LocalTonNanoRaw(not_null<Main::Session*> session) {
	return EnsureState(session).localTonNano;
}

void AddLocalStars(not_null<Main::Session*> session, int64 amount) {
	auto &state = EnsureState(session);
	state.localStars = std::clamp<int64>(
		state.localStars + amount,
		0,
		kMaxStarsBalance);
	SaveState(state);
	state.balanceUpdates.fire({});
}

void AddLocalTonNano(not_null<Main::Session*> session, int64 nanoAmount) {
	auto &state = EnsureState(session);
	state.localTonNano = std::clamp<int64>(
		state.localTonNano + nanoAmount,
		0,
		kMaxTonNanoBalance);
	SaveState(state);
	state.balanceUpdates.fire({});
}

void SetLocalStars(not_null<Main::Session*> session, int64 amount) {
	auto &state = EnsureState(session);
	state.localStars = std::clamp<int64>(amount, 0, kMaxStarsBalance);
	SaveState(state);
	state.balanceUpdates.fire({});
}

void SetLocalTonNano(not_null<Main::Session*> session, int64 nanoAmount) {
	auto &state = EnsureState(session);
	state.localTonNano = std::clamp<int64>(
		nanoAmount,
		0,
		kMaxTonNanoBalance);
	SaveState(state);
	state.balanceUpdates.fire({});
}

rpl::producer<> BalanceUpdates(not_null<Main::Session*> session) {
	return EnsureState(session).balanceUpdates.events();
}

void ResetSessionCache(not_null<Main::Session*> session) {
	const auto key = session->userId().bare;
	auto &map = SessionStates();
	const auto i = map.find(key);
	if (i != map.end() && i->second->session == session) {
		map.erase(i);
	}
}

const std::vector<BackdropPreset> &BackdropPresets() {
	static const auto kPresets = std::vector<BackdropPreset>{
		{
			.name = u"Sapphire"_q,
			.centerColor = QColor(0x28, 0x67, 0xB2),
			.edgeColor = QColor(0x11, 0x2F, 0x5C),
			.patternColor = QColor(0x8E, 0xC8, 0xFF),
			.textColor = QColor(0xD2, 0xEA, 0xFF),
			.id = 1,
			.rarityPermille = 15,
		},
		{
			.name = u"Onyx Black"_q,
			.centerColor = QColor(0x3B, 0x3D, 0x45),
			.edgeColor = QColor(0x16, 0x17, 0x1C),
			.patternColor = QColor(0x9A, 0xA0, 0xAE),
			.textColor = QColor(0xD9, 0xDE, 0xE8),
			.id = 2,
			.rarityPermille = 5,
		},
		{
			.name = u"Emerald"_q,
			.centerColor = QColor(0x1F, 0x8A, 0x5B),
			.edgeColor = QColor(0x0D, 0x42, 0x2C),
			.patternColor = QColor(0x83, 0xF2, 0xB8),
			.textColor = QColor(0xCC, 0xFA, 0xE3),
			.id = 3,
			.rarityPermille = 12,
		},
		{
			.name = u"Ruby"_q,
			.centerColor = QColor(0xB8, 0x32, 0x4E),
			.edgeColor = QColor(0x57, 0x14, 0x24),
			.patternColor = QColor(0xFF, 0x99, 0xAF),
			.textColor = QColor(0xFF, 0xD6, 0xDF),
			.id = 4,
			.rarityPermille = 10,
		},
		{
			.name = u"Amethyst"_q,
			.centerColor = QColor(0x74, 0x40, 0xB5),
			.edgeColor = QColor(0x37, 0x1B, 0x5E),
			.patternColor = QColor(0xCA, 0xA4, 0xFF),
			.textColor = QColor(0xEC, 0xDC, 0xFF),
			.id = 5,
			.rarityPermille = 14,
		},
		{
			.name = u"Pure Gold"_q,
			.centerColor = QColor(0xC2, 0x8B, 0x1F),
			.edgeColor = QColor(0x5E, 0x3D, 0x0A),
			.patternColor = QColor(0xFF, 0xE2, 0x8A),
			.textColor = QColor(0xFF, 0xF3, 0xCC),
			.id = 6,
			.rarityPermille = 3,
		},
		{
			.name = u"Neon Cyan"_q,
			.centerColor = QColor(0x16, 0x88, 0x99),
			.edgeColor = QColor(0x0A, 0x40, 0x4D),
			.patternColor = QColor(0x7E, 0xF3, 0xFF),
			.textColor = QColor(0xCE, 0xFA, 0xFF),
			.id = 7,
			.rarityPermille = 18,
		},
		{
			.name = u"Rose Quartz"_q,
			.centerColor = QColor(0xB5, 0x4B, 0x89),
			.edgeColor = QColor(0x54, 0x1D, 0x3F),
			.patternColor = QColor(0xFF, 0xA8, 0xDB),
			.textColor = QColor(0xFF, 0xDB, 0xF0),
			.id = 8,
			.rarityPermille = 20,
		},
	};
	return kPresets;
}

QString RarityLabel(Data::UniqueGiftRarity rarity) {
	switch (rarity) {
	case Data::UniqueGiftRarity::Legendary:
		return Tr(u"\u041B\u0435\u0433\u0435\u043D\u0434\u0430\u0440\u043D\u044B\u0439"_q, u"Legendary"_q);
	case Data::UniqueGiftRarity::Epic:
		return Tr(u"\u042D\u043F\u0438\u0447\u0435\u0441\u043A\u0438\u0439"_q, u"Epic"_q);
	case Data::UniqueGiftRarity::Rare:
		return Tr(u"\u0420\u0435\u0434\u043A\u0438\u0439"_q, u"Rare"_q);
	case Data::UniqueGiftRarity::Uncommon:
		return Tr(u"\u041D\u0435\u043E\u0431\u044B\u0447\u043D\u044B\u0439"_q, u"Uncommon"_q);
	default:
		return Tr(u"\u041E\u0431\u044B\u0447\u043D\u044B\u0439"_q, u"Common"_q);
	}
}

DocumentData *ResolvePatternDocument(
		not_null<Main::Session*> session,
		not_null<DocumentData*> modelDocument) {
	return FindFallbackSticker(session, modelDocument.get());
}

std::shared_ptr<Data::UniqueGift> BuildUniqueGift(
		not_null<Main::Session*> session,
		const GiftDraft &draft,
		int resolvedNumber,
		PeerId fromPeerId) {
	if (draft.existingUnique) {
		auto result = std::make_shared<Data::UniqueGift>(*draft.existingUnique);
		result->ownerId = draft.recipient->id;
		result->ownerName = draft.recipient->name();
		result->starsForResale = -1;
		result->nanoTonForResale = -1;
		result->onlyAcceptTon = false;
		result->starsForTransfer = -1;
		result->themeUser = nullptr;
		if (resolvedNumber > 0 && result->number <= 0) {
			result->number = resolvedNumber;
		}
		if (!draft.message.empty() || !result->originalDetails.recipientId) {
			result->originalDetails = Data::UniqueGiftOriginalDetails{
				.senderId = draft.anonymous ? PeerId(0) : fromPeerId,
				.recipientId = draft.recipient->id,
				.date = base::unixtime::now(),
				.message = draft.message,
			};
		}
		return result;
	}

	const auto &presets = BackdropPresets();
	const auto &backdrop = draft.backdrop.name.isEmpty()
		? presets.front()
		: draft.backdrop;
	const auto modelDoc = draft.modelDocument.get();
	auto patternDoc = draft.patternDocument
		? draft.patternDocument
		: ResolvePatternDocument(session, draft.modelDocument);
	if (!patternDoc) {
		patternDoc = modelDoc;
	}
	if (patternDoc != modelDoc) {
		patternDoc->overrideEmojiUsesTextColor(true);
	}

	const auto num = std::max(1, resolvedNumber);
	const auto title = draft.title.trimmed().isEmpty()
		? u"AyuGram Collectible"_q
		: draft.title.trimmed();

	auto result = std::make_shared<Data::UniqueGift>();
	result->id = Data::CollectibleId(uint64(num) + kLocalChatGiftIdBase);
	result->initialGiftId = draft.sourceGiftId;
	result->title = title;
	result->slug = u"ayu-"_q + SanitizeSlug(title) + u"-"_q + QString::number(num);
	result->ownerId = draft.recipient->id;
	result->ownerName = draft.recipient->name();
	result->releasedBy = draft.releasedBy;
	result->number = num;
	result->starsForResale = -1;
	result->nanoTonForResale = -1;
	result->starsForTransfer = -1;
	result->model = Data::UniqueGiftModel{
		{ u"Original"_q, (draft.rarity == Data::UniqueGiftRarity::Default) ? 25 : int(draft.rarity) },
		not_null(modelDoc),
	};
	result->pattern = Data::UniqueGiftPattern{
		{ backdrop.name + u" Pattern"_q, 12 },
		not_null(patternDoc),
	};
	result->backdrop = Data::UniqueGiftBackdrop{
		{ backdrop.name, backdrop.rarityPermille },
		backdrop.centerColor,
		backdrop.edgeColor,
		backdrop.patternColor,
		backdrop.textColor,
		backdrop.id,
	};
	result->originalDetails = Data::UniqueGiftOriginalDetails{
		.senderId = draft.anonymous ? PeerId(0) : fromPeerId,
		.recipientId = draft.recipient->id,
		.date = base::unixtime::now(),
		.message = draft.message,
	};
	return result;
}

SendResult SendVisualGift(
		not_null<Main::Session*> session,
		const GiftDraft &draft) {
	if (!AyuSettings::getInstance().localGifts()) {
		return {
			.error = Tr(
				u"\u041B\u043E\u043A\u0430\u043B\u044C\u043D\u044B\u0435 NFT-\u043F\u043E\u0434\u0430\u0440\u043A\u0438 \u043E\u0442\u043A\u043B\u044E\u0447\u0435\u043D\u044B \u0432 \u043D\u0430\u0441\u0442\u0440\u043E\u0439\u043A\u0430\u0445 AyuGram."_q,
				u"Local NFT gifts are disabled in AyuGram settings."_q),
		};
	}

	auto &state = EnsureState(session);
	if (draft.price) {
		if (draft.price.ton()) {
			const auto requiredNano = draft.price.whole() * CreditsAmount::kOneStarInNano
				+ draft.price.nano();
			const auto currentTon = session->credits().tonBalance();
			if (currentTon.ton() ? (currentTon < draft.price) : true) {
				return {
					.error = Tr(
						u"\u041D\u0435\u0434\u043E\u0441\u0442\u0430\u0442\u043E\u0447\u043D\u043E TON \u043D\u0430 \u0431\u0430\u043B\u0430\u043D\u0441\u0435. \u041F\u043E\u043F\u043E\u043B\u043D\u0438\u0442\u0435 \u043B\u043E\u043A\u0430\u043B\u044C\u043D\u044B\u0439 \u0431\u0430\u043B\u0430\u043D\u0441 TON."_q,
						u"Insufficient TON balance. Add local TON first."_q),
				};
			}
			state.localTonNano = std::max<int64>(0, state.localTonNano - requiredNano);
		} else {
			const auto requiredStars = draft.price.whole();
			const auto currentStars = session->credits().balance();
			if (currentStars < draft.price) {
				return {
					.error = Tr(
						u"\u041D\u0435\u0434\u043E\u0441\u0442\u0430\u0442\u043E\u0447\u043D\u043E \u0437\u0432\u0451\u0437\u0434. \u041F\u043E\u043F\u043E\u043B\u043D\u0438\u0442\u0435 \u043B\u043E\u043A\u0430\u043B\u044C\u043D\u044B\u0439 \u0431\u0430\u043B\u0430\u043D\u0441."_q,
						u"Insufficient Stars balance. Add local Stars first."_q),
				};
			}
			state.localStars = std::max<int64>(0, state.localStars - requiredStars);
		}
	}

	const auto seq = state.nextSeq++;
	const auto now = base::unixtime::now();
	const auto number = (draft.number > 0) ? draft.number : int(seq);
	auto unique = BuildUniqueGift(session, draft, number, session->userPeerId());
	if (!unique) {
		return {
			.error = Tr(
				u"\u041D\u0435 \u0443\u0434\u0430\u043B\u043E\u0441\u044C \u0441\u043E\u0437\u0434\u0430\u0442\u044C \u043F\u043E\u0434\u0430\u0440\u043E\u043A."_q,
				u"Failed to build collectible gift."_q),
		};
	}
	unique->id = Data::CollectibleId(uint64(seq) + kLocalChatGiftIdBase);

	const auto manageId = MakeManageId(draft.recipient, seq);
	auto record = StoredGiftRecord{
		.seq = seq,
		.ownerPeerId = draft.recipient->id.value,
		.fromPeerId = session->userPeerId().value,
		.date = now,
		.priceStars = draft.price.ton() ? 0 : draft.price.whole(),
		.priceTonNano = draft.price.ton()
			? (draft.price.whole() * CreditsAmount::kOneStarInNano + draft.price.nano())
			: 0,
		.number = unique->number,
		.sourceGiftId = draft.sourceGiftId ? draft.sourceGiftId : unique->initialGiftId,
		.releasedByPeerId = draft.releasedBy ? draft.releasedBy->id.value : 0,
		.limitedCount = draft.limitedCount,
		.limitedLeft = draft.limitedLeft,
		.pinned = draft.saveToProfile,
		.hidden = !draft.saveToProfile,
		.anonymous = draft.anonymous,
		.title = unique->title,
		.slug = unique->slug,
		.messageText = draft.message.text,
		.modelName = unique->model.name,
		.modelRarity = unique->model.rarityValue,
		.patternName = unique->pattern.name,
		.patternRarity = unique->pattern.rarityValue,
		.backdropName = unique->backdrop.name,
		.backdropId = unique->backdrop.id,
		.backdropRarity = unique->backdrop.rarityValue,
		.centerColor = unique->backdrop.centerColor.rgba(),
		.edgeColor = unique->backdrop.edgeColor.rgba(),
		.patternColor = unique->backdrop.patternColor.rgba(),
		.textColor = unique->backdrop.textColor.rgba(),
		.docStreamVersion = AppVersion,
		.modelDocBytes = SerializeDocumentBytes(unique->model.document.get()),
		.patternDocBytes = SerializeDocumentBytes(unique->pattern.document.get()),
	};

	std::optional<Data::SavedStarGift> savedGift;
	if (draft.saveToProfile) {
		state.gifts.insert(state.gifts.begin(), record);
		savedGift = MaterializeSavedGift(session, record);
	}
	SaveState(state);
	if (draft.price) {
		state.balanceUpdates.fire({});
	}

	InsertLocalGiftMessage(
		session,
		draft.recipient,
		unique,
		draft.message,
		draft.anonymous,
		draft.saveToProfile,
		draft.existingUnique != nullptr,
		record.priceStars,
		draft.saveToProfile ? manageId : Data::SavedStarGiftId(),
		now);

	if (draft.saveToProfile) {
		NotifyPeerGiftChange(session, draft.recipient, manageId, state);
	}

	return {
		.ok = true,
		.manageId = draft.saveToProfile ? manageId : Data::SavedStarGiftId(),
		.savedGift = savedGift,
		.unique = unique,
	};
}

bool IsLocalGift(
		not_null<Main::Session*> session,
		const Data::SavedStarGiftId &id) {
	const auto seq = SeqFromManageId(id);
	if (!seq) {
		return false;
	}
	const auto &state = EnsureState(session);
	for (const auto &record : state.gifts) {
		if (record.seq == seq) {
			return !id.chat() || (record.ownerPeerId == id.chat()->id.value);
		}
	}
	return false;
}

Data::SavedStarGiftId FindEntryGiftId(
		not_null<Main::Session*> session,
		const Data::CreditsHistoryEntry &entry) {
	if (!entry.stargift) {
		return {};
	}
	if (entry.bareEntryOwnerId && entry.giftChannelSavedId) {
		const auto id = Data::SavedStarGiftId::Chat(
			session->data().peer(PeerId(entry.bareEntryOwnerId)),
			entry.giftChannelSavedId);
		if (IsLocalGift(session, id)) {
			return id;
		}
	}
	if (entry.bareMsgId) {
		const auto id = Data::SavedStarGiftId::User(MsgId(int64(entry.bareMsgId)));
		if (IsLocalGift(session, id)) {
			return id;
		}
	}
	return {};
}

std::optional<Data::SavedStarGift> FindSavedGift(
		not_null<Main::Session*> session,
		not_null<PeerData*> owner,
		const Data::SavedStarGiftId &id) {
	const auto seq = SeqFromManageId(id);
	if (!seq) {
		return std::nullopt;
	}
	const auto &state = EnsureState(session);
	for (const auto &record : state.gifts) {
		if (record.seq == seq && record.ownerPeerId == owner->id.value) {
			return MaterializeSavedGift(session, record);
		}
	}
	return std::nullopt;
}

std::vector<Data::SavedStarGift> SavedGiftsForPeer(
		not_null<PeerData*> peer,
		bool includeHidden) {
	auto result = std::vector<Data::SavedStarGift>();
	if (!AyuSettings::getInstance().localGifts()) {
		return result;
	}
	const auto session = &peer->session();
	const auto &state = EnsureState(session);
	for (const auto &record : state.gifts) {
		if (record.ownerPeerId != peer->id.value) {
			continue;
		} else if (!includeHidden && record.hidden) {
			continue;
		}
		if (auto materialized = MaterializeSavedGift(session, record)) {
			result.push_back(std::move(*materialized));
		}
	}
	std::stable_sort(begin(result), end(result), [](const auto &a, const auto &b) {
		if (a.pinned != b.pinned) {
			return a.pinned > b.pinned;
		}
		return a.date > b.date;
	});
	return result;
}

int VisibleCountForPeer(not_null<PeerData*> peer) {
	if (!AyuSettings::getInstance().localGifts()) {
		return 0;
	}
	const auto &state = EnsureState(&peer->session());
	auto count = 0;
	for (const auto &record : state.gifts) {
		if (record.ownerPeerId == peer->id.value && !record.hidden) {
			++count;
		}
	}
	return count;
}

int TotalCountForPeer(not_null<PeerData*> peer) {
	if (!AyuSettings::getInstance().localGifts()) {
		return 0;
	}
	const auto &state = EnsureState(&peer->session());
	auto count = 0;
	for (const auto &record : state.gifts) {
		if (record.ownerPeerId == peer->id.value) {
			++count;
		}
	}
	return count;
}

bool TogglePinned(
		not_null<Main::Session*> session,
		not_null<PeerData*> owner,
		const Data::SavedStarGiftId &id) {
	const auto seq = SeqFromManageId(id);
	if (!seq) {
		return false;
	}
	auto &state = EnsureState(session);
	for (auto &record : state.gifts) {
		if (record.seq == seq) {
			record.pinned = !record.pinned;
			if (record.pinned) {
				record.hidden = false;
			}
			const auto actualOwner = session->data().peer(PeerId(record.ownerPeerId));
			const auto action = record.pinned
				? Data::GiftUpdate::Action::Pin
				: Data::GiftUpdate::Action::Unpin;
			SaveState(state);
			NotifyPeerGiftChange(session, actualOwner, id, state, action);
			if (actualOwner != owner) {
				NotifyPeerGiftChange(session, owner, id, state);
			}
			return true;
		}
	}
	return false;
}

bool ToggleSaved(
		not_null<Main::Session*> session,
		not_null<PeerData*> owner,
		const Data::SavedStarGiftId &id,
		bool save) {
	const auto seq = SeqFromManageId(id);
	if (!seq) {
		return false;
	}
	auto &state = EnsureState(session);
	for (auto &record : state.gifts) {
		if (record.seq == seq) {
			record.hidden = !save;
			if (!save) {
				record.pinned = false;
			}
			const auto actualOwner = session->data().peer(PeerId(record.ownerPeerId));
			const auto action = save
				? Data::GiftUpdate::Action::Save
				: Data::GiftUpdate::Action::Unsave;
			SaveState(state);
			NotifyPeerGiftChange(session, actualOwner, id, state, action);
			if (actualOwner != owner) {
				NotifyPeerGiftChange(session, owner, id, state);
			}
			return true;
		}
	}
	return false;
}

bool TransferLocalGift(
		not_null<Main::Session*> session,
		not_null<PeerData*> currentOwner,
		not_null<PeerData*> recipient,
		const Data::SavedStarGiftId &id) {
	const auto seq = SeqFromManageId(id);
	if (!seq) {
		return false;
	}
	auto &state = EnsureState(session);
	for (auto &record : state.gifts) {
		if (record.seq == seq) {
			const auto oldOwner = session->data().peer(PeerId(record.ownerPeerId));
			record.ownerPeerId = recipient->id.value;
			record.pinned = true;
			record.hidden = false;
			record.date = base::unixtime::now();
			const auto newManageId = MakeManageId(recipient, record.seq);
			auto unique = MaterializeUniqueGift(session, record);
			SaveState(state);
			InsertLocalGiftMessage(
				session,
				recipient,
				unique,
				TextWithEntities{ record.messageText },
				record.anonymous,
				true,
				true,
				record.priceStars,
				newManageId,
				record.date);
			NotifyPeerGiftChange(
				session,
				oldOwner,
				id,
				state,
				Data::GiftUpdate::Action::Transfer);
			if (currentOwner != oldOwner) {
				NotifyPeerGiftChange(session, currentOwner, id, state);
			}
			NotifyPeerGiftChange(session, recipient, newManageId, state);
			return true;
		}
	}
	return false;
}

bool RemoveLocalGift(
		not_null<Main::Session*> session,
		not_null<PeerData*> owner,
		const Data::SavedStarGiftId &id,
		bool refundStars) {
	const auto seq = SeqFromManageId(id);
	if (!seq) {
		return false;
	}
	auto &state = EnsureState(session);
	for (auto it = state.gifts.begin(); it != state.gifts.end(); ++it) {
		if (it->seq == seq) {
			const auto actualOwner = session->data().peer(PeerId(it->ownerPeerId));
			if (refundStars && it->priceStars > 0) {
				state.localStars = std::clamp<int64>(
					state.localStars + it->priceStars,
					0,
					kMaxStarsBalance);
			}
			state.gifts.erase(it);
			SaveState(state);
			if (refundStars) {
				state.balanceUpdates.fire({});
			}
			NotifyPeerGiftChange(
				session,
				actualOwner,
				id,
				state,
				Data::GiftUpdate::Action::Delete);
			if (actualOwner != owner) {
				NotifyPeerGiftChange(session, owner, id, state);
			}
			return true;
		}
	}
	return false;
}

rpl::producer<GiftUpdateEvent> GiftUpdates(not_null<Main::Session*> session) {
	return EnsureState(session).giftUpdates.events();
}

} // namespace Ayu::LocalGifts
