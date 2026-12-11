#include "ayu/features/local_gifts/local_gifts_box.h"

#include "api/api_premium.h"
#include "ayu/ayu_settings.h"
#include "ayu/features/local_gifts/local_gifts.h"
#include "boxes/peer_list_box.h"
#include "boxes/peer_list_controllers.h"
#include "boxes/star_gift_box.h"
#include "chat_helpers/compose/compose_show.h"
#include "chat_helpers/stickers_gift_box_pack.h"
#include "core/credits_amount.h"
#include "data/components/credits.h"
#include "data/data_channel.h"
#include "data/data_document.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "data/data_user.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "styles/style_boxes.h"
#include "styles/style_credits.h"
#include "styles/style_info.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "ui/boxes/boost_box.h"
#include "ui/boxes/emoji_stake_box.h"
#include "ui/controls/sub_tabs.h"
#include "ui/controls/ton_common.h"
#include "ui/layers/generic_box.h"
#include "ui/text/format_values.h"
#include "ui/text/text_utilities.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/fields/number_input.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include <QtCore/QPointer>

namespace Ayu::LocalGifts {
namespace {

struct CatalogEntry {
	QString title;
	not_null<DocumentData*> document;
	uint64 sourceGiftId = 0;
	int64 defaultStars = 250;
	PeerData *releasedBy = nullptr;
	int limitedCount = 0;
	int limitedLeft = 0;
	std::shared_ptr<Data::UniqueGift> existingUnique;
};

[[nodiscard]] int NextRarityIndex(Data::UniqueGiftRarity r) {
	switch (r) {
	case Data::UniqueGiftRarity::Uncommon: return 1;
	case Data::UniqueGiftRarity::Rare: return 2;
	case Data::UniqueGiftRarity::Epic: return 3;
	case Data::UniqueGiftRarity::Legendary: return 4;
	default: return 0;
	}
}

[[nodiscard]] Data::UniqueGiftRarity RarityByIndex(int index) {
	switch ((index % 5 + 5) % 5) {
	case 0: return Data::UniqueGiftRarity::Default;
	case 1: return Data::UniqueGiftRarity::Uncommon;
	case 2: return Data::UniqueGiftRarity::Rare;
	case 3: return Data::UniqueGiftRarity::Epic;
	case 4: return Data::UniqueGiftRarity::Legendary;
	}
	return Data::UniqueGiftRarity::Rare;
}

} // namespace

void ShowLocalBalanceBox(
		not_null<Window::SessionController*> controller,
		bool startWithTon) {
	const auto session = &controller->session();
	session->credits().load(true);
	session->credits().tonLoad();

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"\u041B\u043E\u043A\u0430\u043B\u044C\u043D\u044B\u0439 \u0431\u0430\u043B\u0430\u043D\u0441 Stars / TON"_q,
			u"Local Stars & TON Balance"_q)));

		const auto container = box->verticalLayout();
		const auto activeTab = box->lifetime().make_state<rpl::variable<QString>>(
			startWithTon ? u"ton"_q : u"stars"_q);

		const auto tabs = container->add(
			object_ptr<Ui::SubTabs>(
				container,
				st::defaultSubTabs,
				Ui::SubTabsOptions{
					.selected = activeTab->current(),
					.centered = true,
				},
				std::vector<Ui::SubTabsTab>{
					{ u"stars"_q, TextWithEntities{ u"Telegram Stars"_q } },
					{ u"ton"_q, TextWithEntities{ u"TON"_q } },
				}),
			style::margins(0, 0, 0, st::defaultVerticalListSkip));

		tabs->activated() | rpl::on_next([=](const QString &id) {
			tabs->setActiveTab(id);
			*activeTab = id;
		}, tabs->lifetime());

		auto balanceSummary = rpl::combine(
			activeTab->value(),
			session->credits().balanceValue(),
			session->credits().tonBalanceValue(),
			rpl::single(rpl::empty) | rpl::then(BalanceUpdates(session))
		) | rpl::map([=](
				const QString &tab,
				CreditsAmount totalStars,
				CreditsAmount totalTon,
				rpl::empty_value) {
			if (tab == u"ton"_q) {
				const auto local = LocalTon(session);
				const auto totalText = totalTon
					? Lang::FormatCreditsAmountDecimal(totalTon)
					: u"0"_q;
				const auto localText = local
					? Lang::FormatCreditsAmountDecimal(local)
					: u"0"_q;
				return Tr(
					u"\u041E\u0431\u0449\u0438\u0439 \u0431\u0430\u043B\u0430\u043D\u0441: %1 TON (\u043B\u043E\u043A\u0430\u043B\u044C\u043D\u043E \u0434\u043E\u0431\u0430\u0432\u043B\u0435\u043D\u043E: %2 TON)"_q,
					u"Total balance: %1 TON (local added: %2 TON)"_q
				).arg(totalText, localText);
			}
			const auto local = LocalStars(session);
			const auto totalText = Lang::FormatCreditsAmountDecimal(totalStars);
			const auto localText = Lang::FormatCreditsAmountDecimal(local);
			return Tr(
				u"\u041E\u0431\u0449\u0438\u0439 \u0431\u0430\u043B\u0430\u043D\u0441: %1 Stars (\u043B\u043E\u043A\u0430\u043B\u044C\u043D\u043E \u0434\u043E\u0431\u0430\u0432\u043B\u0435\u043D\u043E: %2)"_q,
				u"Total balance: %1 Stars (local added: %2)"_q
			).arg(totalText, localText);
		});

		Ui::AddDividerText(container, std::move(balanceSummary));

		const auto starsWrap = container->add(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				container,
				object_ptr<Ui::VerticalLayout>(container)));
		const auto tonWrap = container->add(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				container,
				object_ptr<Ui::VerticalLayout>(container)));

		starsWrap->setDuration(0)->toggleOn(
			activeTab->value() | rpl::map([](const QString &t) {
				return t == u"stars"_q;
			}));
		tonWrap->setDuration(0)->toggleOn(
			activeTab->value() | rpl::map([](const QString &t) {
				return t == u"ton"_q;
			}));

		const auto notifyAdded = [=, weak = base::make_weak(box)](const QString &text) {
			if (const auto strong = weak.get()) {
				Ui::StartFireworks(strong->parentWidget());
			}
			controller->showToast(text);
		};

		{
			const auto inner = starsWrap->entity();
			Ui::AddSkip(inner);
			Ui::AddSubsectionTitle(
				inner,
				rpl::single(Tr(
					u"\u0411\u044B\u0441\u0442\u0440\u043E\u0435 \u043F\u043E\u043F\u043E\u043B\u043D\u0435\u043D\u0438\u0435 Stars"_q,
					u"Quick Add Stars"_q)));

			const auto addPreset = [&](int64 amount, const QString &label) {
				Settings::AddButtonWithIcon(
					inner,
					rpl::single(Tr(
						u"\u0414\u043E\u0431\u0430\u0432\u0438\u0442\u044C %1 Stars"_q,
						u"Add %1 Stars"_q).arg(label)),
					st::settingsButton,
					{ &st::menuIconStar }
				)->setClickedCallback([=] {
					AddLocalStars(session, amount);
					notifyAdded(Tr(
						u"+%1 Stars \u0434\u043E\u0431\u0430\u0432\u043B\u0435\u043D\u043E \u043B\u043E\u043A\u0430\u043B\u044C\u043D\u043E"_q,
						u"+%1 Stars added locally"_q).arg(label));
				});
			};
			addPreset(100, u"100"_q);
			addPreset(1000, u"1 000"_q);
			addPreset(10000, u"10 000"_q);
			addPreset(50000, u"50 000"_q);

			Ui::AddSkip(inner);
			Ui::AddSubsectionTitle(
				inner,
				rpl::single(Tr(
					u"\u0421\u0432\u043E\u044F \u0441\u0443\u043C\u043C\u0430 Stars"_q,
					u"Custom Stars Amount"_q)));

			const auto starsField = Ui::AddStarsInputField(inner, {
				.value = std::optional<int64>(1000),
				.max = 1'000'000'000LL,
			});

			Ui::AddSkip(inner);
			const auto starsAction = [=](bool exact) {
				const auto amount = starsField->getLastText().toLongLong();
				if (amount < 0 || (!exact && amount <= 0)) {
					starsField->showError();
					return;
				}
				if (exact) {
					SetLocalStars(session, amount);
					notifyAdded(Tr(
						u"\u041B\u043E\u043A\u0430\u043B\u044C\u043D\u044B\u0439 \u0431\u0430\u043B\u0430\u043D\u0441 Stars \u0443\u0441\u0442\u0430\u043D\u043E\u0432\u043B\u0435\u043D: %1"_q,
						u"Local Stars balance set to %1"_q).arg(amount));
				} else {
					AddLocalStars(session, amount);
					notifyAdded(Tr(
						u"+%1 Stars \u0434\u043E\u0431\u0430\u0432\u043B\u0435\u043D\u043E \u043B\u043E\u043A\u0430\u043B\u044C\u043D\u043E"_q,
						u"+%1 Stars added locally"_q).arg(amount));
				}
			};
			inner->add(
				object_ptr<Ui::RoundButton>(
					inner,
					rpl::single(Tr(
						u"\u0414\u043E\u0431\u0430\u0432\u0438\u0442\u044C \u0443\u043A\u0430\u0437\u0430\u043D\u043D\u044B\u0435 Stars"_q,
						u"Add Entered Stars"_q)),
					st::defaultActiveButton),
				st::boxRowPadding
			)->setClickedCallback([=] { starsAction(false); });
			Ui::AddSkip(inner, st::defaultVerticalListSkip / 2);
			Settings::AddButtonWithIcon(
				inner,
				rpl::single(Tr(
					u"\u0417\u0430\u0434\u0430\u0442\u044C \u044D\u0442\u043E \u0437\u043D\u0430\u0447\u0435\u043D\u0438\u0435 \u0442\u043E\u0447\u043D\u043E"_q,
					u"Set Exact Local Stars"_q)),
				st::settingsButton,
				{ &st::menuIconReplace }
			)->setClickedCallback([=] { starsAction(true); });
			Settings::AddButtonWithIcon(
				inner,
				rpl::single(Tr(
					u"\u0421\u0431\u0440\u043E\u0441\u0438\u0442\u044C \u043B\u043E\u043A\u0430\u043B\u044C\u043D\u044B\u0435 Stars"_q,
					u"Reset Local Stars"_q)),
				st::settingsAttentionButtonWithIcon,
				{ &st::menuIconDeleteAttention }
			)->setClickedCallback([=] {
				SetLocalStars(session, 0);
				controller->showToast(Tr(
					u"\u041B\u043E\u043A\u0430\u043B\u044C\u043D\u044B\u0435 Stars \u0441\u0431\u0440\u043E\u0448\u0435\u043D\u044B"_q,
					u"Local Stars reset"_q));
			});
		}

		{
			const auto inner = tonWrap->entity();
			Ui::AddSkip(inner);
			Ui::AddSubsectionTitle(
				inner,
				rpl::single(Tr(
					u"\u0411\u044B\u0441\u0442\u0440\u043E\u0435 \u043F\u043E\u043F\u043E\u043B\u043D\u0435\u043D\u0438\u0435 TON"_q,
					u"Quick Add TON"_q)));

			const auto addTonPreset = [&](int64 wholeTon) {
				Settings::AddButtonWithIcon(
					inner,
					rpl::single(Tr(
						u"\u0414\u043E\u0431\u0430\u0432\u0438\u0442\u044C %1 TON"_q,
						u"Add %1 TON"_q).arg(wholeTon)),
					st::settingsButton,
					{ &st::menuIconTon }
				)->setClickedCallback([=] {
					AddLocalTonNano(session, wholeTon * CreditsAmount::kOneStarInNano);
					notifyAdded(Tr(
						u"+%1 TON \u0434\u043E\u0431\u0430\u0432\u043B\u0435\u043D\u043E \u043B\u043E\u043A\u0430\u043B\u044C\u043D\u043E"_q,
						u"+%1 TON added locally"_q).arg(wholeTon));
				});
			};
			addTonPreset(1);
			addTonPreset(10);
			addTonPreset(50);
			addTonPreset(250);

			Ui::AddSkip(inner);
			Ui::AddSubsectionTitle(
				inner,
				rpl::single(Tr(
					u"\u0421\u0432\u043E\u044F \u0441\u0443\u043C\u043C\u0430 TON"_q,
					u"Custom TON Amount"_q)));

			const auto tonField = Ui::AddTonInputField(inner, {
				.value = 10 * CreditsAmount::kOneStarInNano,
			});

			Ui::AddSkip(inner);
			const auto tonAction = [=](bool exact) {
				const auto parsed = Ui::ParseTonAmountString(tonField->getLastText());
				if (!parsed || (!exact && *parsed <= 0) || *parsed < 0) {
					tonField->showError();
					return;
				}
				const auto formatted = Ui::FormatTonAmount(*parsed).full;
				if (exact) {
					SetLocalTonNano(session, *parsed);
					notifyAdded(Tr(
						u"\u041B\u043E\u043A\u0430\u043B\u044C\u043D\u044B\u0439 \u0431\u0430\u043B\u0430\u043D\u0441 TON \u0443\u0441\u0442\u0430\u043D\u043E\u0432\u043B\u0435\u043D: %1 TON"_q,
						u"Local TON balance set to %1 TON"_q).arg(formatted));
				} else {
					AddLocalTonNano(session, *parsed);
					notifyAdded(Tr(
						u"+%1 TON \u0434\u043E\u0431\u0430\u0432\u043B\u0435\u043D\u043E \u043B\u043E\u043A\u0430\u043B\u044C\u043D\u043E"_q,
						u"+%1 TON added locally"_q).arg(formatted));
				}
			};
			inner->add(
				object_ptr<Ui::RoundButton>(
					inner,
					rpl::single(Tr(
						u"\u0414\u043E\u0431\u0430\u0432\u0438\u0442\u044C \u0443\u043A\u0430\u0437\u0430\u043D\u043D\u044B\u0439 TON"_q,
						u"Add Entered TON"_q)),
					st::defaultActiveButton),
				st::boxRowPadding
			)->setClickedCallback([=] { tonAction(false); });
			Ui::AddSkip(inner, st::defaultVerticalListSkip / 2);
			Settings::AddButtonWithIcon(
				inner,
				rpl::single(Tr(
					u"\u0417\u0430\u0434\u0430\u0442\u044C \u044D\u0442\u043E \u0437\u043D\u0430\u0447\u0435\u043D\u0438\u0435 \u0442\u043E\u0447\u043D\u043E"_q,
					u"Set Exact Local TON"_q)),
				st::settingsButton,
				{ &st::menuIconReplace }
			)->setClickedCallback([=] { tonAction(true); });
			Settings::AddButtonWithIcon(
				inner,
				rpl::single(Tr(
					u"\u0421\u0431\u0440\u043E\u0441\u0438\u0442\u044C \u043B\u043E\u043A\u0430\u043B\u044C\u043D\u044B\u0439 TON"_q,
					u"Reset Local TON"_q)),
				st::settingsAttentionButtonWithIcon,
				{ &st::menuIconDeleteAttention }
			)->setClickedCallback([=] {
				SetLocalTonNano(session, 0);
				controller->showToast(Tr(
					u"\u041B\u043E\u043A\u0430\u043B\u044C\u043D\u044B\u0439 TON \u0441\u0431\u0440\u043E\u0448\u0435\u043D"_q,
					u"Local TON reset"_q));
			});
		}

		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	}));
}

void ShowLocalNftSendBox(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> recipient,
		const std::optional<Data::StarGift> &initialGift) {
	const auto session = &controller->session();
	session->credits().load(true);
	session->credits().tonLoad();

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"\u041E\u0442\u043F\u0440\u0430\u0432\u0438\u0442\u044C NFT-\u043F\u043E\u0434\u0430\u0440\u043E\u043A (AyuGram)"_q,
			u"Send Visual NFT Gift (AyuGram)"_q)));

		struct State {
			not_null<PeerData*> recipient;
			std::vector<CatalogEntry> catalog;
			int giftIndex = 0;
			int backdropIndex = 0;
			Data::UniqueGiftRarity rarity = Data::UniqueGiftRarity::Rare;
			int number = 777;
			QString payMode = u"stars"_q;
			int64 customStars = 250;
			int64 customTonNano = 5 * CreditsAmount::kOneStarInNano;
			bool anonymous = false;
			bool saveToProfile = true;
			TextWithEntities message;
			Ui::VerticalLayout *previewHost = nullptr;
			QPointer<QWidget> previewWidget;
			rpl::variable<int> version = 0;
			std::shared_ptr<Api::PremiumGiftCodeOptions> api;
		};
		const auto state = box->lifetime().make_state<State>(State{
			.recipient = recipient,
			.api = std::make_shared<Api::PremiumGiftCodeOptions>(recipient),
		});

		const auto populateCatalog = [=](const std::vector<Data::StarGift> &serverGifts) {
			state->catalog.clear();
			if (initialGift) {
				const auto title = initialGift->unique
					? initialGift->unique->title
					: (!initialGift->resellTitle.isEmpty()
						? initialGift->resellTitle
						: Tr(u"\u041A\u043E\u043B\u043B\u0435\u043A\u0446\u0438\u043E\u043D\u043D\u044B\u0439 \u043F\u043E\u0434\u0430\u0440\u043E\u043A"_q, u"Collectible Gift"_q));
				state->catalog.push_back({
					.title = title,
					.document = initialGift->document,
					.sourceGiftId = initialGift->id,
					.defaultStars = std::max<int64>(100, initialGift->stars),
					.releasedBy = initialGift->releasedBy,
					.limitedCount = initialGift->limitedCount,
					.limitedLeft = initialGift->limitedLeft,
					.existingUnique = initialGift->unique,
				});
			}
			for (const auto &g : serverGifts) {
				if (initialGift && g.id == initialGift->id) {
					continue;
				}
				const auto title = g.unique
					? g.unique->title
					: (!g.resellTitle.isEmpty()
						? g.resellTitle
						: (u"Gift #"_q + QString::number(g.id % 10000)));
				state->catalog.push_back({
					.title = title,
					.document = g.document,
					.sourceGiftId = g.id,
					.defaultStars = g.stars > 0 ? g.stars : 250,
					.releasedBy = g.releasedBy,
					.limitedCount = g.limitedCount,
					.limitedLeft = g.limitedLeft,
					.existingUnique = g.unique,
				});
			}
			if (state->catalog.empty()) {
				auto &packs = session->giftBoxStickersPacks();
				const std::pair<QString, DocumentData*> fallbacks[] = {
					{ u"Diamond Star"_q, packs.lookup(12) },
					{ u"Crystal Crown"_q, packs.lookup(6) },
					{ u"Golden Gift"_q, packs.lookup(3) },
					{ u"Royal Box"_q, packs.lookup(24) },
					{ u"Emerald Gem"_q, packs.tonLookup(10) },
					{ u"TON Relic"_q, packs.tonLookup(50) },
				};
				for (const auto &[title, doc] : fallbacks) {
					if (doc) {
						state->catalog.push_back({
							.title = title,
							.document = not_null(doc),
							.defaultStars = 250,
						});
					}
				}
			}
			state->giftIndex = 0;
		};

		populateCatalog({});
		if (initialGift) {
			if (initialGift->unique) {
				state->number = std::max(1, initialGift->unique->number);
				state->rarity = initialGift->unique->model.rarityType();
				if (initialGift->unique->onlyAcceptTon
					|| initialGift->unique->nanoTonForResale > 0) {
					state->payMode = u"ton"_q;
					state->customTonNano = std::max<int64>(
						CreditsAmount::kOneStarInNano / 10,
						initialGift->unique->nanoTonForResale);
				} else if (initialGift->unique->starsForResale > 0) {
					state->payMode = u"stars"_q;
					state->customStars = initialGift->unique->starsForResale;
				}
			} else if (initialGift->stars > 0) {
				state->customStars = initialGift->stars;
			}
		}

		const auto buildDraft = [=]() -> std::optional<GiftDraft> {
			if (state->catalog.empty()) {
				return std::nullopt;
			}
			const auto idx = (state->giftIndex % int(state->catalog.size())
				+ int(state->catalog.size())) % int(state->catalog.size());
			const auto &item = state->catalog[idx];
			const auto &presets = BackdropPresets();
			const auto bIdx = (state->backdropIndex % int(presets.size())
				+ int(presets.size())) % int(presets.size());
			auto price = CreditsAmount();
			if (state->payMode == u"stars"_q && state->customStars > 0) {
				price = CreditsAmount(state->customStars);
			} else if (state->payMode == u"ton"_q && state->customTonNano > 0) {
				price = CreditsAmount(0, state->customTonNano, CreditsType::Ton);
			}
			return GiftDraft{
				.recipient = state->recipient,
				.title = item.title,
				.modelDocument = item.document,
				.backdrop = presets[bIdx],
				.rarity = state->rarity,
				.number = state->number,
				.message = state->message,
				.price = price,
				.anonymous = state->anonymous,
				.saveToProfile = state->saveToProfile,
				.existingUnique = item.existingUnique,
				.sourceGiftId = item.sourceGiftId,
				.releasedBy = item.releasedBy,
				.limitedCount = item.limitedCount,
				.limitedLeft = item.limitedLeft,
			};
		};

		const auto container = box->verticalLayout();
		state->previewHost = container->add(object_ptr<Ui::VerticalLayout>(container));

		const auto refreshPreview = [=] {
			const auto draft = buildDraft();
			if (!draft || !state->previewHost) {
				return;
			}
			if (const auto old = state->previewWidget.data()) {
				delete old;
			}
			const auto unique = BuildUniqueGift(
				session,
				*draft,
				draft->number,
				session->userPeerId());
			const auto costText = draft->price
				? TextWithEntities{ Lang::FormatCreditsAmountDecimal(draft->price) }
				: TextWithEntities{ Tr(u"\u041B\u043E\u043A\u0430\u043B\u044C\u043D\u043E"_q, u"Local"_q) };
			auto messageProducer = state->version.value() | rpl::map([=] {
				return Ui::UniqueGiftCoverMessage{
					.text = state->message,
					.placeholder = Tr(
						u"\u0414\u043E\u0431\u0430\u0432\u044C\u0442\u0435 \u043F\u043E\u0434\u043F\u0438\u0441\u044C..."_q,
						u"Optional message..."_q),
					.sender = session->user(),
					.hidden = state->anonymous,
				};
			});
			auto preview = Ui::MakeUniqueGiftPreview(
				state->previewHost,
				state->recipient,
				unique,
				costText,
				std::move(messageProducer));
			state->previewWidget = preview.data();
			state->previewHost->add(std::move(preview));
			state->previewHost->resizeToWidth(box->width());
		};

		refreshPreview();

		Settings::AddButtonWithLabel(
			container,
			rpl::single(Tr(u"\u041F\u043E\u043B\u0443\u0447\u0430\u0442\u0435\u043B\u044C"_q, u"Recipient"_q)),
			state->version.value() | rpl::map([=] {
				return state->recipient->isSelf()
					? tr::lng_saved_messages(tr::now)
					: state->recipient->name();
			}),
			st::settingsButton,
			{ &st::menuIconProfile }
		)->setClickedCallback([=] {
			struct PickerHolder {
				QPointer<PeerListBox> box;
			};
			const auto holder = std::make_shared<PickerHolder>();
			auto picker = std::make_unique<ChooseRecipientBoxController>(
				session,
				[=](not_null<Data::Thread*> thread) {
					if (const auto pbox = holder->box.data()) {
						pbox->closeBox();
					}
					state->recipient = thread->peer();
					state->version = state->version.current() + 1;
					refreshPreview();
				},
				[](not_null<Data::Thread*> thread) {
					const auto peer = thread->peer();
					return peer->isUser() || peer->isChannel();
				});
			controller->show(Box<PeerListBox>(std::move(picker), [=](not_null<PeerListBox*> pbox) {
				holder->box = pbox.get();
				pbox->setTitle(rpl::single(Tr(
					u"\u0412\u044B\u0431\u043E\u0440 \u043F\u043E\u043B\u0443\u0447\u0430\u0442\u0435\u043B\u044F"_q,
					u"Choose Recipient"_q)));
				pbox->addButton(tr::lng_cancel(), [=] { pbox->closeBox(); });
			}), LayerOption::KeepOther);
		});

		Settings::AddButtonWithLabel(
			container,
			rpl::single(Tr(u"\u041C\u043E\u0434\u0435\u043B\u044C NFT"_q, u"NFT Model"_q)),
			state->version.value() | rpl::map([=] {
				if (state->catalog.empty()) {
					return Tr(u"\u0417\u0430\u0433\u0440\u0443\u0437\u043A\u0430..."_q, u"Loading..."_q);
				}
				const auto count = int(state->catalog.size());
				const auto idx = (state->giftIndex % count + count) % count;
				return u"%1 (%2/%3)"_q
					.arg(state->catalog[idx].title)
					.arg(idx + 1)
					.arg(count);
			}),
			st::settingsButton,
			{ &st::menuIconGiftPremium }
		)->setClickedCallback([=] {
			if (!state->catalog.empty()) {
				state->giftIndex = (state->giftIndex + 1) % int(state->catalog.size());
				state->version = state->version.current() + 1;
				refreshPreview();
			}
		});

		Settings::AddButtonWithLabel(
			container,
			rpl::single(Tr(u"\u0424\u043E\u043D (Backdrop)"_q, u"Backdrop Theme"_q)),
			state->version.value() | rpl::map([=] {
				const auto &presets = BackdropPresets();
				const auto idx = state->backdropIndex % int(presets.size());
				return presets[idx].name;
			}),
			st::settingsButton,
			{ &st::menuIconUniqueProfile }
		)->setClickedCallback([=] {
			const auto &presets = BackdropPresets();
			state->backdropIndex = (state->backdropIndex + 1) % int(presets.size());
			state->version = state->version.current() + 1;
			refreshPreview();
		});

		Settings::AddButtonWithLabel(
			container,
			rpl::single(Tr(u"\u0420\u0435\u0434\u043A\u043E\u0441\u0442\u044C"_q, u"Rarity"_q)),
			state->version.value() | rpl::map([=] {
				return RarityLabel(state->rarity);
			}),
			st::settingsButton,
			{ &st::menuIconUnique }
		)->setClickedCallback([=] {
			state->rarity = RarityByIndex(NextRarityIndex(state->rarity) + 1);
			state->version = state->version.current() + 1;
			refreshPreview();
		});

		Ui::AddSkip(container);
		Ui::AddSubsectionTitle(
			container,
			rpl::single(Tr(u"\u041D\u043E\u043C\u0435\u0440 \u044D\u043A\u0437\u0435\u043C\u043F\u043B\u044F\u0440\u0430 (#)"_q, u"Collectible Number (#)"_q)));
		const auto numberField = Ui::AddStarsInputField(container, {
			.value = std::optional<int64>(state->number),
			.max = 999'999'999LL,
		});
		QObject::connect(numberField, &Ui::NumberInput::changed, [=] {
			const auto val = numberField->getLastText().toInt();
			state->number = std::max(1, val);
			state->version = state->version.current() + 1;
			refreshPreview();
		});

		Ui::AddSkip(container);
		Ui::AddSubsectionTitle(
			container,
			rpl::single(Tr(u"\u0421\u043F\u043E\u0441\u043E\u0431 \u043E\u043F\u043B\u0430\u0442\u044B"_q, u"Payment Currency"_q)));

		const auto payTabs = container->add(
			object_ptr<Ui::SubTabs>(
				container,
				st::defaultSubTabs,
				Ui::SubTabsOptions{
					.selected = state->payMode,
					.centered = true,
				},
				std::vector<Ui::SubTabsTab>{
					{ u"free"_q, TextWithEntities{ Tr(u"\u0411\u0435\u0441\u043F\u043B\u0430\u0442\u043D\u043E"_q, u"Free"_q) } },
					{ u"stars"_q, TextWithEntities{ u"Stars"_q } },
					{ u"ton"_q, TextWithEntities{ u"TON"_q } },
				}),
			style::margins(0, 0, 0, st::defaultVerticalListSkip));

		const auto starsPriceWrap = container->add(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				container,
				object_ptr<Ui::VerticalLayout>(container)));
		const auto tonPriceWrap = container->add(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				container,
				object_ptr<Ui::VerticalLayout>(container)));

		const auto starsCostField = Ui::AddStarsInputField(starsPriceWrap->entity(), {
			.value = std::optional<int64>(state->customStars),
			.max = 1'000'000'000LL,
		});
		QObject::connect(starsCostField, &Ui::NumberInput::changed, [=] {
			state->customStars = std::max<int64>(0, starsCostField->getLastText().toLongLong());
			state->version = state->version.current() + 1;
			refreshPreview();
		});

		const auto tonCostField = Ui::AddTonInputField(tonPriceWrap->entity(), {
			.value = state->customTonNano,
		});
		tonCostField->changes() | rpl::on_next([=] {
			if (const auto parsed = Ui::ParseTonAmountString(tonCostField->getLastText())) {
				state->customTonNano = std::max<int64>(0, *parsed);
				state->version = state->version.current() + 1;
				refreshPreview();
			}
		}, tonCostField->lifetime());

		const auto payModeVar = box->lifetime().make_state<rpl::variable<QString>>(
			state->payMode);
		starsPriceWrap->setDuration(0)->toggleOn(
			payModeVar->value() | rpl::map([](const QString &mode) {
				return mode == u"stars"_q;
			}));
		tonPriceWrap->setDuration(0)->toggleOn(
			payModeVar->value() | rpl::map([](const QString &mode) {
				return mode == u"ton"_q;
			}));

		payTabs->activated() | rpl::on_next([=](const QString &id) {
			payTabs->setActiveTab(id);
			state->payMode = id;
			*payModeVar = id;
			state->version = state->version.current() + 1;
			refreshPreview();
		}, payTabs->lifetime());

		Settings::AddButtonWithLabel(
			container,
			rpl::single(Tr(u"\u041F\u043E\u043F\u043E\u043B\u043D\u0438\u0442\u044C \u0431\u0430\u043B\u0430\u043D\u0441 Stars / TON"_q, u"Top Up Local Balance"_q)),
			rpl::combine(
				session->credits().balanceValue(),
				session->credits().tonBalanceValue(),
				state->version.value()
			) | rpl::map([=](CreditsAmount stars, CreditsAmount ton, int) {
				if (state->payMode == u"ton"_q) {
					return (ton ? Lang::FormatCreditsAmountDecimal(ton) : u"0"_q) + u" TON"_q;
				}
				return Lang::FormatCreditsAmountDecimal(stars) + u" Stars"_q;
			}),
			st::settingsButton,
			{ &st::menuIconAdd }
		)->setClickedCallback([=] {
			ShowLocalBalanceBox(controller, state->payMode == u"ton"_q);
		});

		Ui::AddSkip(container);
		const auto messageField = Ui::AddStarGiftMessageField(
			controller->uiShow(),
			container,
			box,
			rpl::single(Tr(u"\u041F\u043E\u0434\u043F\u0438\u0441\u044C \u043A NFT (\u043D\u0435\u043E\u0431\u044F\u0437\u0430\u0442\u0435\u043B\u044C\u043D\u043E)"_q, u"Message (optional)"_q)),
			QString());
		messageField->changes() | rpl::on_next([=] {
			auto textWithTags = messageField->getTextWithAppliedMarkdown();
			state->message = TextWithEntities{
				std::move(textWithTags.text),
				TextUtilities::ConvertTextTagsToEntities(textWithTags.tags),
			};
			state->version = state->version.current() + 1;
		}, messageField->lifetime());

		Ui::AddSkip(container);
		const auto anonBtn = Settings::AddButtonWithIcon(
			container,
			rpl::single(Tr(u"\u0421\u043A\u0440\u044B\u0442\u044C \u043C\u043E\u0451 \u0438\u043C\u044F"_q, u"Hide my name"_q)),
			st::settingsButton);
		anonBtn->toggleOn(rpl::single(state->anonymous));
		anonBtn->toggledValue() | rpl::on_next([=](bool value) {
			state->anonymous = value;
			state->version = state->version.current() + 1;
		}, anonBtn->lifetime());

		const auto saveBtn = Settings::AddButtonWithIcon(
			container,
			rpl::single(Tr(u"\u0421\u043E\u0445\u0440\u0430\u043D\u0438\u0442\u044C \u0432 \u043F\u0440\u043E\u0444\u0438\u043B\u044C"_q, u"Save to profile"_q)),
			st::settingsButton);
		saveBtn->toggleOn(rpl::single(state->saveToProfile));
		saveBtn->toggledValue() | rpl::on_next([=](bool value) {
			state->saveToProfile = value;
		}, saveBtn->lifetime());

		const auto reqLife = box->lifetime().make_state<rpl::lifetime>();
		*reqLife = state->api->requestStarGifts(
		) | rpl::on_error_done([](const QString &) {}, [=, weak = base::make_weak(box)] {
			if (!weak.get()) {
				return;
			}
			const auto &loaded = state->api->starGifts();
			if (!loaded.empty()) {
				populateCatalog(loaded);
				state->version = state->version.current() + 1;
				refreshPreview();
			}
		});

		box->addButton(rpl::single(Tr(
			u"\u041E\u0442\u043F\u0440\u0430\u0432\u0438\u0442\u044C NFT"_q,
			u"Send Visual NFT"_q)), [=, weak = base::make_weak(box)] {
			const auto draft = buildDraft();
			if (!draft) {
				controller->showToast(Tr(
					u"\u041A\u0430\u0442\u0430\u043B\u043E\u0433 \u043F\u043E\u0434\u0430\u0440\u043A\u043E\u0432 \u0435\u0449\u0451 \u0437\u0430\u0433\u0440\u0443\u0436\u0430\u0435\u0442\u0441\u044F"_q,
					u"Gift catalog is still loading"_q));
				return;
			}
			const auto res = SendVisualGift(session, *draft);
			if (!res.ok) {
				controller->showToast(res.error);
				if (draft->price) {
					ShowLocalBalanceBox(controller, draft->price.ton());
				}
				return;
			}
			if (const auto strong = weak.get()) {
				Ui::StartFireworks(strong->parentWidget());
				strong->closeBox();
			}
			controller->showToast(Tr(
				u"NFT-\u043F\u043E\u0434\u0430\u0440\u043E\u043A \u043E\u0442\u043F\u0440\u0430\u0432\u043B\u0435\u043D \u0432\u0438\u0437\u0443\u0430\u043B\u044C\u043D\u043E"_q,
				u"Visual NFT gift sent"_q));
			controller->showPeerHistory(draft->recipient);
		});
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

void ShowLocalGiftRecipientChooser(
		not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	struct Holder {
		QPointer<PeerListBox> box;
	};
	const auto holder = std::make_shared<Holder>();
	auto listController = std::make_unique<ChooseRecipientBoxController>(
		session,
		[=](not_null<Data::Thread*> thread) {
			if (const auto box = holder->box.data()) {
				box->closeBox();
			}
			ShowLocalNftSendBox(controller, thread->peer());
		},
		[](not_null<Data::Thread*> thread) {
			const auto peer = thread->peer();
			return peer->isUser() || peer->isChannel();
		});
	controller->show(Box<PeerListBox>(std::move(listController), [=](not_null<PeerListBox*> box) {
		holder->box = box.get();
		box->setTitle(rpl::single(Tr(
			u"\u041A\u043E\u043C\u0443 \u043E\u0442\u043F\u0440\u0430\u0432\u0438\u0442\u044C NFT-\u043F\u043E\u0434\u0430\u0440\u043E\u043A"_q,
			u"Choose NFT Gift Recipient"_q)));
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

} // namespace Ayu::LocalGifts
