#include "AbyssGameMode.h"
#include "AbyssLoc.h"
#include "AbyssPlayerController.h"
#include "AbyssHUD.h"
#include "SubmarinePawn.h"
#include "DiverPawn.h"
#include "RestaurantDome.h"
#include "RestaurantWalker.h"
#include "CatchableFish.h"
#include "AquariumTank.h"
#include "AbyssSfx.h"
#include "AbyssSave.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "Camera/PlayerCameraManager.h"
#include "Kismet/GameplayStatics.h"
#include "RestaurantCustomer.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "AbyssRestaurant.h"
#include "UnrealClient.h"
#include "Misc/CommandLine.h"
#include "HAL/PlatformMisc.h"

AAbyssGameMode::AAbyssGameMode()
{
	PrimaryActorTick.bCanEverTick = true;
	DefaultPawnClass = ASubmarinePawn::StaticClass();
	PlayerControllerClass = AAbyssPlayerController::StaticClass();
	HUDClass = AAbyssHUD::StaticClass();
}

AAbyssGameMode* AAbyssGameMode::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? Cast<AAbyssGameMode>(W->GetAuthGameMode()) : nullptr;
}

void AAbyssGameMode::StartPlay()
{
	for (TActorIterator<ARestaurantDome> It(GetWorld()); It; ++It)
	{
		if (It->bInteriorSpace) ServiceDome = *It;
		else DockDome = *It;
	}
	// Older maps with a single dome: it does both jobs
	if (!ServiceDome.IsValid()) ServiceDome = DockDome;
	if (!DockDome.IsValid()) DockDome = ServiceDome;

	bAutoTest = FParse::Param(FCommandLine::Get(), TEXT("AbyssAutoTest"));
	UE_LOG(LogAbyss, Log, TEXT("StartPlay: ServiceDome=%s DockDome=%s AutoTest=%d"),
		ServiceDome.IsValid() ? *ServiceDome->GetName() : TEXT("none"), DockDome.IsValid() ? *DockDome->GetName() : TEXT("none"), bAutoTest ? 1 : 0);
	Super::StartPlay();
	if (LoadGame())
	{
		ShowToast(FString::Printf(TEXT("Welcome back - Day %d.   [F1] tutorial   [F8] new game"), Day), FLinearColor(0.6f, 0.95f, 1.f), 6.f);
	}
	else if (!bAutoTest) StartTutorial();
	else ShowToast(TEXT("Day 1 - Find fish. Hover & press [E] to dive out with net/speargun. Dock with [E]."), FLinearColor(0.6f, 0.95f, 1.f), 7.f);
}

void AAbyssGameMode::Tick(float Dt)
{
	Super::Tick(Dt);
	ToastTime = FMath::Max(0.f, ToastTime - Dt);
	ToastLock = FMath::Max(0.f, ToastLock - Dt);
	// a landed fish can only be let go for a few seconds
	for (int32 i = Pending.Num() - 1; i >= 0; --i)
	{
		Pending[i].Time += Dt;
		if (Pending[i].Time > ReleaseWindow || Phase != EAbyssPhase::Explore) Pending.RemoveAt(i);
	}
	NewGameArmed = FMath::Max(0.f, NewGameArmed - Dt);
	if (Phase == EAbyssPhase::Ending) EndingTime += Dt;
	if (bAutoTest) TickAutoTest(Dt);
	if (bTutorial) TickTutorial(Dt);
	if (!bPlacedSub)
	{
		if (ASubmarinePawn* S = Cast<ASubmarinePawn>(UGameplayStatics::GetPlayerPawn(this, 0)))
		{
			Sub = S;
			bPlacedSub = true;
			PlaceSubAtDock();
		}
	}
}

void AAbyssGameMode::ShowToastLocked(const FString& Msg, const FLinearColor& Color, float Duration)
{
	ToastLock = 0.f;
	ShowToast(Msg, Color, Duration);
	ToastLock = Duration * 0.8f;
}

// ------------------------------------------------------------------ ocean ledger

namespace
{
	// per species: stock regained each night (%), and what keeping one adult costs (%)
	const float GRecover[AbyssData::NumFish] = { 15.f, 10.f, 8.f };
	const float GAdultCost[AbyssData::NumFish] = { 3.f, 5.f, 8.f };
}

const TCHAR* AAbyssGameMode::SizeName(uint8 Size)
{
	return Size == 0 ? LOCS("Juvenile", "幼鱼") : Size == 2 ? LOCS("Breeder", "怀卵亲鱼") : LOCS("Adult", "成鱼");
}

float AAbyssGameMode::Recovery(int32 Fish) const
{
	// a collapsed stock struggles to breed
	return GRecover[Fish] * (Pop[Fish] < 30.f ? 0.5f : 1.f);
}

float AAbyssGameMode::CatchCost(int32 Fish, uint8 Size) const
{
	// a juvenile never got to breed; a breeder takes its eggs with it
	return GAdultCost[Fish] * (Size == 0 ? 1.6f : Size == 2 ? 2.f : 1.f);
}

int32 AAbyssGameMode::Quota(int32 Fish) const
{
	if (IsClosed(Fish)) return 0;
	return FMath::Max(0, FMath::FloorToInt(Recovery(Fish) / GAdultCost[Fish] + 0.01f));
}

bool AAbyssGameMode::OceanGoal(FString& Out) const
{
	switch (Day)
	{
	case 1: Out = LOCS("Ocean goal: release a juvenile or breeder [R]", "海洋目标：放生 1 条幼鱼或亲鱼 [R]"); return DayYoungReleased >= 1;
	case 2: Out = LOCS("Ocean goal: keep every species within quota", "海洋目标：每种鱼都不超过建议配额"); return DayOverQuota == 0;
	case 3: Out = LOCS("Ocean goal: tuna are migrating - keep none", "海洋目标：金枪鱼洄游日，一条不留"); return DayKept[1] == 0;
	case 4: Out = LOCS("Ocean goal: grouper spawning - keep no breeder", "海洋目标：石斑鱼产卵季，不留怀卵亲鱼"); return DayKeptBreeder[2] == 0;
	default: Out = LOCS("Ocean goal: end the night with reef health 70+", "海洋目标：今晚结束时礁区健康 70 以上"); return ReefHealth >= 70.f;
	}
}

bool AAbyssGameMode::ReleaseLast()
{
	if (Pending.Num() == 0 || !LedgerActive()) return false;
	const FPendingRelease P = Pending.Pop();
	const int32 Fi = (int32)P.Type;
	if (Stock[Fi] <= 0 || Live[Fi] <= 0) return false;
	Stock[Fi]--;
	Live[Fi]--;
	if (P.bPrime && Prime[Fi] > 0) Prime[Fi]--;
	// a fish that was calm swims off unhurt; a stressed one survives only half the time
	Pop[Fi] = FMath::Min(100.f, Pop[Fi] + P.Cost * (P.bCalm ? 1.f : 0.5f));
	DayKept[Fi] = FMath::Max(0, DayKept[Fi] - 1);
	DayReleased[Fi]++;
	if (P.Size == 0) DayKeptYoung = FMath::Max(0, DayKeptYoung - 1);
	if (P.Size == 2) DayKeptBreeder[Fi] = FMath::Max(0, DayKeptBreeder[Fi] - 1);
	if (P.bOver) { DayOverQuota = FMath::Max(0, DayOverQuota - 1); ReefHealth = FMath::Min(100.f, ReefHealth + 3.f); }
	int32 Credit = 0;
	if (P.Size != 1) { Credit = 2; ++DayYoungReleased; }
	OceanCredit += Credit; CreditToday += Credit;
	AbyssSfx::Play(this, TEXT("Bubble"));
	const FString FishName = AbyssLoc::Translate(AbyssData::Fish(P.Type).Name);
	FString Msg = FString(LOCS("Released: ", "已放生：")) + FishName + TEXT(" (") + SizeName(P.Size) + TEXT(")");
	if (!P.bCalm) Msg += LOCS("  - it was stressed, half survive", "  - 它受过惊，存活率减半");
	if (Credit > 0) Msg += FString(LOCS("   +", "   海洋信用 +")) + FString::FromInt(Credit) + LOCS(" ocean credit", "");
	ShowToastLocked(Msg, FLinearColor(0.5f, 1.f, 0.85f), 3.f);
	return true;
}

void AAbyssGameMode::RefreshFishPopulation()
{
	if (!LedgerActive()) return;
	// how many of each species swim on the reef today follows its stock
	TArray<ACatchableFish*> ByType[AbyssData::NumFish];
	for (TActorIterator<ACatchableFish> It(GetWorld()); It; ++It) ByType[(int32)It->Type].Add(*It);
	for (int32 i = 0; i < AbyssData::NumFish; ++i)
	{
		TArray<ACatchableFish*>& L = ByType[i];
		// school leaders last, so a thinned school still has its leader
		L.Sort([](const ACatchableFish& A, const ACatchableFish& B) { return A.Leader.IsValid() && !B.Leader.IsValid(); });
		const int32 Want = FMath::Clamp(FMath::CeilToInt(L.Num() * FMath::Max(Pop[i], 15.f) / 100.f), L.Num() > 0 ? 1 : 0, L.Num());
		const int32 Off = L.Num() - Want;
		for (int32 k = 0; k < L.Num(); ++k) L[k]->SetDormant(k < Off);
	}
}

void AAbyssGameMode::CloseOceanDay()
{
	if (!LedgerActive()) return;
	Pending.Reset();
	FString G;
	bGoalMetToday = OceanGoal(G);
	float Sum = 0.f;
	for (int32 i = 0; i < AbyssData::NumFish; ++i)
	{
		PopCaught[i] = Pop[i];
		Pop[i] = FMath::Min(100.f, Pop[i] + Recovery(i));
		Sum += Pop[i];
	}
	// the reef drifts toward what its fish stocks can support
	const float Target = 20.f + 0.75f * Sum / AbyssData::NumFish;
	ReefHealth += (Target - ReefHealth) * 0.35f;
	if (bGoalMetToday) { OceanCredit += 3; CreditToday += 3; ReefHealth += 2.f; }
	ReefHealth = FMath::Clamp(ReefHealth, 0.f, 100.f);
	UE_LOG(LogAbyss, Log, TEXT("Ocean ledger day %d: pop %.0f/%.0f/%.0f reef %.1f goal %d credit %d"), Day, Pop[0], Pop[1], Pop[2], ReefHealth, bGoalMetToday ? 1 : 0, OceanCredit);
}

void AAbyssGameMode::ShowToast(const FString& Msg, const FLinearColor& Color, float Duration)
{
	if (ToastLock > 0.f) return;
	Toast = Msg;
	ToastColor = Color;
	ToastTime = Duration;
}

int32 AAbyssGameMode::CargoCount() const
{
	int32 N = 0;
	for (int32 i = 0; i < AbyssData::NumFish; ++i) N += Stock[i];
	return N;
}

bool AAbyssGameMode::AddFish(EFishType Type, bool bPrime, bool bAlive, uint8 Size, bool bCalm)
{
	if (CargoCount() >= CargoCapacity) return false;
	const int32 Fi = (int32)Type;
	if (LedgerActive())
	{
		const FString FishName = AbyssLoc::Translate(AbyssData::Fish(Type).Name);
		if (IsClosed(Fi))
		{
			if (bAlive)
			{
				// a closed species goes straight back
				ShowToastLocked(FishName + LOCS(" stock is below 20% - closed today. Released.", " 存量低于 20%，今日禁捕，已放生。"), FLinearColor(0.5f, 1.f, 0.8f), 3.5f);
				AbyssSfx::Play(this, TEXT("Bubble"));
				return true;
			}
			ReefHealth = FMath::Max(0.f, ReefHealth - 5.f);
			++DayClosedSpeared;
			ShowToastLocked(FString(LOCS("Speared a closed species (", "鱼叉打死了禁捕的 ")) + FishName + LOCS(")!  Reef health -5", "！礁区健康 -5"), FLinearColor(1.f, 0.4f, 0.3f), 4.f);
		}
		// a juvenile has not grown into a prime fish yet
		if (Size == 0) bPrime = false;
		const float Cost = CatchCost(Fi, Size);
		Pop[Fi] = FMath::Max(0.f, Pop[Fi] - Cost);
		DayKept[Fi]++;
		if (Size == 0) ++DayKeptYoung;
		if (Size == 2) DayKeptBreeder[Fi]++;
		bool bOver = false;
		if (DayKept[Fi] > Quota(Fi) && !IsClosed(Fi))
		{
			bOver = true;
			++DayOverQuota;
			ReefHealth = FMath::Max(0.f, ReefHealth - 3.f);
		}
		if (bAlive)
		{
			FPendingRelease P;
			P.Type = Type; P.Size = Size; P.bPrime = bPrime; P.bCalm = bCalm; P.bOver = bOver; P.Cost = Cost;
			Pending.Add(P);
			if (Pending.Num() > 4) Pending.RemoveAt(0);
		}
	}
	Stock[(int32)Type]++;
	if (bPrime) Prime[(int32)Type]++;
	if (bAlive) Live[(int32)Type]++;
	AbyssSfx::Play(this, bPrime ? TEXT("Sparkle") : TEXT("Bubble"));
	if (Type == EFishType::Grouper) bGrouperFoundToday = true;
	return true;
}

bool AAbyssGameMode::TakeFish(int32 Fish, bool bWantPrime)
{
	if (Fish < 0 || Fish >= AbyssData::NumFish || Stock[Fish] <= 0) return false;
	const int32 Normal = Stock[Fish] - Prime[Fish];
	const bool bPrime = Prime[Fish] > 0 && (bWantPrime || Normal <= 0);
	Stock[Fish]--;
	if (bPrime) Prime[Fish]--;
	Live[Fish] = FMath::Min(Live[Fish], Stock[Fish]);
	return bPrime;
}

// ------------------------------------------------------------------ aquarium

bool AAbyssGameMode::TankAdd(int32 Fish)
{
	if (Fish < 0 || Fish >= AbyssData::NumFish) return false;
	if (Live[Fish] <= 0) { ShowToast(TEXT("Only fish caught alive (net or claw) can go on show"), FLinearColor(1.f, 0.6f, 0.3f), 2.2f); return false; }
	if (Tank.Num() >= TankSlots) { ShowToast(TEXT("The display tank is full"), FLinearColor(1.f, 0.6f, 0.3f), 1.8f); return false; }
	--Live[Fish];
	FTankFish T;
	T.Type = (EFishType)Fish;
	// the ordinary ones go on show first; prime fish are worth more on a plate
	T.bPrime = TakeFish(Fish, false);
	Tank.Add(T);
	AbyssSfx::Play(this, TEXT("Bubble"));
	RefreshTank();
	return true;
}

bool AAbyssGameMode::TankRemove(int32 Index)
{
	if (!Tank.IsValidIndex(Index)) return false;
	const FTankFish T = Tank[Index];
	Tank.RemoveAt(Index);
	// back to the fridge, still alive
	Stock[(int32)T.Type]++;
	Live[(int32)T.Type]++;
	if (T.bPrime) Prime[(int32)T.Type]++;
	RefreshTank();
	return true;
}

bool AAbyssGameMode::SellLive(int32 Fish)
{
	if (Fish < 0 || Fish >= AbyssData::NumFish) return false;
	if (Live[Fish] <= 0) { ShowToast(TEXT("Only live fish can be sold to the market"), FLinearColor(1.f, 0.6f, 0.3f), 2.f); return false; }
	--Live[Fish];
	const bool bPrime = TakeFish(Fish, false);
	const int32 P = AbyssData::LiveSalePrice((EFishType)Fish, bPrime);
	Money += P;
	AbyssSfx::Play(this, TEXT("Coin"));
	ShowToast(FString::Printf(TEXT("Sold a live %s  +%d"), AbyssData::Fish((EFishType)Fish).Name, P), FLinearColor(1.f, 0.85f, 0.3f), 1.8f);
	return true;
}

bool AAbyssGameMode::ExpandTank()
{
	if (TankSlots >= MaxTankSlots) return false;
	const int32 Cost = ExpandCost();
	if (Money < Cost) { ShowToast(TEXT("Not enough money"), FLinearColor(1.f, 0.4f, 0.3f), 1.5f); return false; }
	Money -= Cost;
	++TankSlots;
	return true;
}

int32 AAbyssGameMode::TankTicketsPerNight() const
{
	int32 N = 0;
	for (const FTankFish& T : Tank) N += AbyssData::TankTicket(T.Type, T.bPrime);
	return N;
}

int32 AAbyssGameMode::TankUpkeepPerNight() const
{
	int32 N = 0;
	for (const FTankFish& T : Tank) N += AbyssData::TankUpkeep(T.Type);
	return N;
}

int32 AAbyssGameMode::TankExtraGuests() const
{
	// every different species on show draws one more guest
	bool Seen[AbyssData::NumFish] = {};
	int32 N = 0;
	for (const FTankFish& T : Tank) if (!Seen[(int32)T.Type]) { Seen[(int32)T.Type] = true; ++N; }
	return N;
}

void AAbyssGameMode::RefreshTank()
{
	ARestaurantDome* Dome = ServiceDome.Get();
	if (!TankActor.IsValid() && Dome && Dome->bLuxLayout)
	{
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		TankActor = GetWorld()->SpawnActor<AAquariumTank>(AAquariumTank::StaticClass(), Dome->GetActorTransform().TransformPosition(Dome->GetTankLocal()), Dome->GetActorRotation(), P);
	}
	if (TankActor.IsValid()) TankActor->SetFish(Tank);
}

// ------------------------------------------------------------------ pantry + tonight's menu

int32 AAbyssGameMode::SeasonCount(int32 Id) const
{
	if (Id <= 0 || Id >= AbyssData::NumSeason) return 0;
	int32 N = 0;
	for (int32 d = 0; d < AbyssData::MaxShelf; ++d) N += Pantry[Id][d];
	return N;
}

int32 AAbyssGameMode::SeasonExpiring(int32 Id) const
{
	return Id > 0 && Id < AbyssData::NumSeason && AbyssData::Season(Id).Shelf > 0 ? Pantry[Id][0] : 0;
}

int32 AAbyssGameMode::PantryCount() const
{
	int32 N = 0;
	for (int32 i = 1; i < AbyssData::NumSeason; ++i) N += SeasonCount(i);
	return N;
}

bool AAbyssGameMode::BuySeason(int32 Id)
{
	if (Id <= 0 || Id >= AbyssData::NumSeason) return false;
	const FSeasonDef& D = AbyssData::Season(Id);
	if (PantryCount() >= PantryCapacity)
	{
		ShowToast(TEXT("The pantry is full"), FLinearColor(1.f, 0.6f, 0.3f), 1.5f);
		return false;
	}
	if (Money < D.Cost)
	{
		ShowToast(TEXT("Not enough money"), FLinearColor(1.f, 0.4f, 0.3f), 1.5f);
		return false;
	}
	Money -= D.Cost;
	Pantry[Id][D.Shelf > 0 ? FMath::Clamp(D.Shelf, 1, AbyssData::MaxShelf) - 1 : 0]++;
	BoughtNow[Id]++;
	AbyssSfx::Play(this, TEXT("Coin"), 0.6f);
	return true;
}

bool AAbyssGameMode::ReturnSeason(int32 Id)
{
	if (Id <= 0 || Id >= AbyssData::NumSeason || BoughtNow[Id] <= 0) return false;
	const FSeasonDef& D = AbyssData::Season(Id);
	int32& Slot = Pantry[Id][D.Shelf > 0 ? FMath::Clamp(D.Shelf, 1, AbyssData::MaxShelf) - 1 : 0];
	if (Slot <= 0) return false;
	--Slot;
	BoughtNow[Id]--;
	Money += D.Cost;
	return true;
}

bool AAbyssGameMode::UseSeason(int32 Id)
{
	if (Id <= 0 || Id >= AbyssData::NumSeason) return false;
	// oldest first
	for (int32 d = 0; d < AbyssData::MaxShelf; ++d)
	{
		if (Pantry[Id][d] > 0) { Pantry[Id][d]--; return true; }
	}
	return false;
}

void AAbyssGameMode::CycleMenu(int32 Dish, int32 Slot, int32 Dir)
{
	if (Dish < 0 || Dish >= AbyssData::NumDishes) return;
	int32& Cur = Slot == 0 ? MenuMain[Dish] : MenuSide[Dish];
	for (int32 k = 0; k < AbyssData::NumSeason; ++k)
	{
		Cur = (Cur + (Dir >= 0 ? 1 : AbyssData::NumSeason - 1)) % AbyssData::NumSeason;
		if (Cur == 0 || AbyssData::Season(Cur).Slot == Slot) return;
	}
}

int32 AAbyssGameMode::DishFinalPrice(int32 Dish, bool bPrimeFish, int32 Main, int32 Side) const
{
	float P = (float)AbyssData::DishPrice(Dish);
	if (bPrimeFish) P *= 1.f + AbyssData::PrimeBonus;
	const FSeasonDef& M = AbyssData::Season(Main);
	const FSeasonDef& G = AbyssData::Season(Side);
	P *= bPrimeFish ? M.PrimeMult : M.Mult;
	P *= bPrimeFish ? G.PrimeMult : G.Mult;
	return FMath::RoundToInt(P);
}

bool AAbyssGameMode::BuyBait()
{
	if (Bait >= MaxBait) { ShowToast(TEXT("The bait box is full"), FLinearColor(1.f, 0.6f, 0.3f), 1.5f); return false; }
	if (Money < BaitCost) { ShowToast(TEXT("Not enough money"), FLinearColor(1.f, 0.4f, 0.3f), 1.5f); return false; }
	Money -= BaitCost;
	++Bait;
	++BaitBoughtNow;
	return true;
}

bool AAbyssGameMode::ReturnBait()
{
	if (BaitBoughtNow <= 0 || Bait <= 0) return false;
	--Bait;
	--BaitBoughtNow;
	Money += BaitCost;
	return true;
}

bool AAbyssGameMode::DropBait(const FVector& At)
{
	if (Phase != EAbyssPhase::Explore) return false;
	if (Bait <= 0)
	{
		ShowToast(TEXT("No bait left - buy more before opening tonight"), FLinearColor(1.f, 0.6f, 0.3f), 2.f);
		return false;
	}
	if (ActiveBait.IsValid()) ActiveBait->Destroy();
	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ActiveBait = GetWorld()->SpawnActor<AAbyssBait>(AAbyssBait::StaticClass(), At, FRotator::ZeroRotator, P);
	AbyssSfx::Play(this, TEXT("Plop"));
	--Bait;
	ShowToast(FString::Printf(TEXT("Bait dropped (%d left) - lights off and wait for the grouper"), Bait), FLinearColor(1.f, 0.75f, 0.45f), 3.f);
	return true;
}

bool AAbyssGameMode::GetBait(FVector& Out) const
{
	if (!ActiveBait.IsValid()) return false;
	Out = ActiveBait->GetActorLocation();
	return true;
}

int32 AAbyssGameMode::UpgradeLevel(int32 Which) const
{
	return Which == 0 ? BatteryLevel : Which == 1 ? LightLevel : Which == 2 ? OxygenLevel : RestaurantTier;
}

int32 AAbyssGameMode::UpgradeCost(int32 Which) const
{
	static const int32 Base[] = { 300, 250, 250, 600 };
	// each level costs ~1.8x the previous one (expansion 2.5x)
	const float Growth = Which == 3 ? 2.5f : 1.8f;
	return FMath::RoundToInt(Base[FMath::Clamp(Which, 0, 3)] * FMath::Pow(Growth, (float)UpgradeLevel(Which)) / 10.f) * 10;
}

void AAbyssGameMode::TryUpgrade(int32 Which)
{
	if (Phase != EAbyssPhase::Summary) return;
	int32& Lvl = Which == 0 ? BatteryLevel : Which == 1 ? LightLevel : Which == 2 ? OxygenLevel : RestaurantTier;
	if (Lvl >= (Which == 3 ? 2 : MaxUpgrade))
	{
		ShowToast(TEXT("Already at max level"), FLinearColor(1.f, 0.8f, 0.3f));
		return;
	}
	const int32 Cost = UpgradeCost(Which);
	if (Money < Cost)
	{
		ShowToast(TEXT("Not enough money"), FLinearColor(1.f, 0.4f, 0.3f));
		return;
	}
	Money -= Cost;
	++Lvl;
	static const TCHAR* Msg[] = {
		TEXT("Battery upgraded - longer dives!"),
		TEXT("Searchlight upgraded - brighter beam, longer claw range!"),
		TEXT("Oxygen tank upgraded - the diver stays out longer!"),
		TEXT("Restaurant expanded - more tables and more guests tonight!") };
	ShowToast(Msg[FMath::Clamp(Which, 0, 3)], FLinearColor(0.4f, 1.f, 0.7f));
	if (Which == 3 && ServiceDome.IsValid()) ServiceDome->ApplyTier(RestaurantTier);
}

// ------------------------------------------------------------------ diving

bool AAbyssGameMode::IsAtStation(EKitchenStep Step) const
{
	const ARestaurantWalker* W = Walker.Get();
	const ARestaurantDome* D = ServiceDome.Get();
	if (!W || !D) return true;
	return FVector::Dist2D(W->GetActorLocation(), D->GetStationLocation(Step)) < 190.f;
}

bool AAbyssGameMode::IsNearKitchen() const
{
	if (ServiceDome.IsValid() && (ServiceDome->bConceptLayout || ServiceDome->bLuxLayout))
	{
		return IsAtStation(EKitchenStep::Slice) || IsAtStation(EKitchenStep::Cook) || IsAtStation(EKitchenStep::Plate);
	}
	const ARestaurantWalker* W = Walker.Get();
	const ARestaurantDome* D = ServiceDome.Get();
	if (!W || !D) return true; // no walker (fallback): allow cooking anywhere
	return FVector::Dist2D(W->GetActorLocation(), D->GetKitchenLocation()) < 480.f;
}

void AAbyssGameMode::RestaurantInteract()
{
	ARestaurantDome* D = ServiceDome.Get();
	if (Phase != EAbyssPhase::Restaurant || !D) return;
	// 0) at the counter: E goes back to the dining room
	if (D->Counter.bOpen)
	{
		D->Counter.bOpen = false;
		return;
	}
	const APawn* P = UGameplayStatics::GetPlayerPawn(this, 0);
	const FVector Me = P ? P->GetActorLocation() : FVector::ZeroVector;
	// 2) carrying a plate: serve it at the guest's table
	if (D->IsCarrying())
	{
		ARestaurantCustomer* T = D->GetCarryTarget();
		if (T && FVector::Dist2D(Me, T->GetActorLocation()) < ServeReach)
		{
			D->DeliverDish();
		}
		else
		{
			ShowToast(TEXT("Carry the dish to the guest - follow the green marker"), FLinearColor(0.5f, 1.f, 0.6f), 1.5f);
		}
		return;
	}
	// 3) a guest nearby wants to order
	{
		TArray<ARestaurantCustomer*> All;
		D->GetCustomers(All);
		ARestaurantCustomer* Best = nullptr;
		float BestD = ServeReach;
		for (ARestaurantCustomer* C : All)
		{
			const float Dd = FVector::Dist2D(Me, C->GetActorLocation());
			if (C->WantsToOrder() && Dd < BestD) { BestD = Dd; Best = C; }
		}
		if (Best)
		{
			D->TakeOrder(Best);
			return;
		}
	}
	// 4) at the kitchen: start the next order
	if (!IsNearKitchen())
	{
		ShowToast(TEXT("Walk to the kitchen counter first"), FLinearColor(1.f, 0.8f, 0.35f), 1.5f);
		return;
	}
	// 4) at the kitchen: open the counter
	TArray<ARestaurantCustomer*> Q;
	D->GetQueue(Q);
	D->Counter.bOpen = true;
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
	{
		FVector Out = (Me - D->GetActorLocation()).GetSafeNormal2D();
		if (Out.IsNearlyZero()) Out = -D->GetActorForwardVector();
		PC->SetControlRotation(FRotator(-8.f, Out.Rotation().Yaw, 0.f));
	}
	if (Q.Num() == 0) ShowToast(TEXT("No orders yet - take orders at the tables [E]"), FLinearColor(1.f, 0.85f, 0.4f), 2.f);
}

bool AAbyssGameMode::IsDiving() const
{
	APawn* P = UGameplayStatics::GetPlayerPawn(this, 0);
	return P && P == Diver.Get();
}

void AAbyssGameMode::ExitSubToDive()
{
	ASubmarinePawn* S = Sub.Get();
	APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
	if (!S || !PC || Phase != EAbyssPhase::Explore || IsDiving()) return;

	const FVector Out = S->GetActorLocation() - S->GetActorUpVector() * 230.f + S->GetActorRightVector() * 120.f;
	const FRotator Rot(0.f, S->GetActorRotation().Yaw, 0.f);
	if (!Diver.IsValid())
	{
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
		Diver = GetWorld()->SpawnActor<ADiverPawn>(ADiverPawn::StaticClass(), Out, Rot, P);
	}
	ADiverPawn* D = Diver.Get();
	if (!D) return;
	D->SetActorHiddenInGame(false);
	D->SetActorEnableCollision(true);
	D->SetActorLocationAndRotation(Out, Rot, false, nullptr, ETeleportType::TeleportPhysics);
	D->BeginDive(S);

	S->SetControlsEnabled(false);
	const FRotator Ctrl = PC->GetControlRotation();
	PC->Possess(D);
	PC->SetControlRotation(Ctrl);
	ShowToast(TEXT("Diving! [1] Speargun  [2] Net  [LMB] Use  -  Return to the hatch with [E]"), FLinearColor(0.6f, 0.95f, 1.f), 5.f);
}

void AAbyssGameMode::ReturnDiverToSub(bool bEmergency)
{
	ASubmarinePawn* S = Sub.Get();
	ADiverPawn* D = Diver.Get();
	APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
	if (!S || !D || !PC) return;

	if (bEmergency)
	{
		// lose half of what this dive caught
		int32 Lost = 0;
		for (int32 i = 0; i < AbyssData::NumFish; ++i)
		{
			const int32 L = D->DiveCatch[i] / 2 + (D->DiveCatch[i] % 2);
			const int32 Take = FMath::Min(L, Stock[i]);
			Stock[i] -= Take;
			Prime[i] = FMath::Min(Prime[i], Stock[i]);
			Live[i] = FMath::Min(Live[i], Stock[i]);
			Lost += Take;
		}
		ShowToast(FString::Printf(TEXT("Out of oxygen! Emergency recall to the sub - lost %d fish"), Lost), FLinearColor(1.f, 0.45f, 0.3f), 4.f);
	}
	else
	{
		ShowToast(TEXT("Back aboard the submarine"), FLinearColor(0.6f, 0.95f, 1.f), 1.5f);
	}

	const FRotator Ctrl = PC->GetControlRotation();
	PC->Possess(S);
	PC->SetControlRotation(Ctrl);
	S->SetControlsEnabled(true);
	D->SetActorHiddenInGame(true);
	D->SetActorEnableCollision(false);
	D->SetActorLocation(S->GetActorLocation() - FVector(0.f, 0.f, 600.f));
}

// ------------------------------------------------------------------ restaurant

void AAbyssGameMode::PlaceSubAtDock()
{
	ASubmarinePawn* S = Sub.Get();
	if (!S || !DockDome.IsValid()) return;
	const FTransform T = DockDome->GetDockSpawn();
	S->SetActorLocationAndRotation(T.GetLocation(), T.Rotator(), false, nullptr, ETeleportType::TeleportPhysics);
	if (AController* C = S->GetController())
	{
		C->SetControlRotation(FRotator(-8.f, T.Rotator().Yaw, 0.f));
	}
}

void AAbyssGameMode::FadeTo(AActor* NewViewTarget, TFunction<void()> AtBlack)
{
	APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
	if (!PC || !PC->PlayerCameraManager)
	{
		if (AtBlack) AtBlack();
		return;
	}
	PC->PlayerCameraManager->StartCameraFade(0.f, 1.f, 0.45f, FLinearColor::Black, false, true);
	TWeakObjectPtr<APlayerController> WeakPC = PC;
	TWeakObjectPtr<AActor> WeakTarget = NewViewTarget;
	GetWorldTimerManager().SetTimer(FadeTimer, FTimerDelegate::CreateWeakLambda(this, [WeakPC, WeakTarget, AtBlack]()
	{
		if (AtBlack) AtBlack();
		if (APlayerController* P = WeakPC.Get())
		{
			if (WeakTarget.IsValid()) P->SetViewTarget(WeakTarget.Get());
			P->PlayerCameraManager->StartCameraFade(1.f, 0.f, 0.8f, FLinearColor::Black, false, false);
		}
	}), 0.5f, false);
}

void AAbyssGameMode::EnterRestaurant(bool bEmergency)
{
	if (Phase != EAbyssPhase::Explore || !ServiceDome.IsValid()) return;
	if (IsDiving()) ReturnDiverToSub(false);
	// first the prep screen (menu + seasoning market); OpenRestaurant() starts the service
	Phase = EAbyssPhase::Prep;
	bEmergencyTow = bEmergency;
	TonightTaste = (ETaste)FMath::RandRange((int32)ETaste::Salty, (int32)ETaste::Fresh);
	for (int32& B : BoughtNow) B = 0;
	BaitBoughtNow = 0;

	NightServed = NightLeft = NightEarned = NightPerfect = NightPrimeServed = NightTasteHits = 0;
	NightCustomers = FMath::Clamp(2 + Day, 3, 5) + RestaurantTier * 2;

	if (ASubmarinePawn* S = GetSub())
	{
		S->SetControlsEnabled(false);
	}

	ARestaurantDome* Dome = ServiceDome.Get();
	if (!Walker.IsValid() && Dome)
	{
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
		Walker = GetWorld()->SpawnActor<ARestaurantWalker>(ARestaurantWalker::StaticClass(), Dome->GetEntranceTransform(), P);
		if (Walker.IsValid()) Walker->SetActorHiddenInGame(true);
	}
	ARestaurantWalker* Wk = Walker.Get();
	FadeTo(Wk ? (AActor*)Wk : (AActor*)Dome, [this, Dome, Wk]()
	{
		PlaceSubAtDock();
		if (Dome)
		{
			Dome->SetInteriorActive(true);
			Dome->ApplyTier(RestaurantTier);
			Dome->MaxConcurrentOrders = 2 + RestaurantTier;
			RefreshTank();
		}
		if (Wk && Dome)
		{
			const FTransform T = Dome->GetEntranceTransform();
			Wk->SetActorLocationAndRotation(T.GetLocation(), T.Rotator(), false, nullptr, ETeleportType::TeleportPhysics);
			Wk->RoomCenter = Dome->GetActorLocation();
			Wk->RoomRadius = Dome->GetFloorRadius();
			Wk->SetActorHiddenInGame(false);
			Wk->SetActorEnableCollision(true);
			if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
			{
				PC->Possess(Wk);
				PC->SetControlRotation(FRotator(-15.f, T.Rotator().Yaw, 0.f));
			}
		}
	});

	if (bEmergency) ShowToast(TEXT("Battery depleted! Emergency tow back to base..."), FLinearColor(1.f, 0.5f, 0.3f), 4.f);
}

void AAbyssGameMode::OpenRestaurant()
{
	if (Phase != EAbyssPhase::Prep) return;
	Phase = EAbyssPhase::Restaurant;
	for (int32& B : BoughtNow) B = 0;
	BaitBoughtNow = 0;
	// the display tank draws a few more guests
	NightCustomers += TankExtraGuests();
	PrepTab = 0;
	AbyssSfx::Play(this, TEXT("Bell"));
	if (ARestaurantDome* Dome = ServiceDome.Get()) Dome->BeginNight(NightCustomers);
	ShowToast(TEXT("Welcome in! Walk around freely (WASD). Cook at the kitchen counter."), FLinearColor(1.f, 0.85f, 0.4f), 5.f);
}

void AAbyssGameMode::OnNightFinished()
{
	if (Phase != EAbyssPhase::Restaurant) return;
	Phase = EAbyssPhase::Summary;
	// the aquarium's night: ticket money in, upkeep out, and every species on show gets a night of study
	NightTickets = TankTicketsPerNight();
	NightUpkeep = TankUpkeepPerNight();
	Money += NightTickets - NightUpkeep;
	CloseOceanDay();
	bool Seen[AbyssData::NumFish] = {};
	for (const FTankFish& T : Tank)
	{
		if (Seen[(int32)T.Type]) continue;
		Seen[(int32)T.Type] = true;
		Studied[(int32)T.Type]++;
	}
}

void AAbyssGameMode::ConfirmPressed()
{
	// the tutorial's welcome and goodbye cards are dismissed with Enter
	if (bTutorial && (TutStep == 0 || TutStep == TutorialSteps - 1))
	{
		if (TutStep == 0) ChooseTutorial(0); else bTutorial = false;
		return;
	}
	if (Phase == EAbyssPhase::Prep) { OpenRestaurant(); return; }
	if (Phase == EAbyssPhase::Summary && Day >= DemoDays && !bEndingShown)
	{
		Phase = EAbyssPhase::Ending;
		EndingTime = 0.f;
		return;
	}
	if (Phase == EAbyssPhase::Ending)
	{
		if (EndingTime < 4.f) return; // let the sequence play
		bEndingShown = true;
		Phase = EAbyssPhase::Summary;
	}
	StartNextDay();
}

void AAbyssGameMode::StartNextDay()
{
	if (Phase != EAbyssPhase::Summary) return;
	++Day;
	bGrouperFoundToday = false;
	// fresh garnishes get a night older; what was on its last night is thrown out
	SpoiledLastNight = 0;
	for (int32 i = 1; i < AbyssData::NumSeason; ++i)
	{
		if (AbyssData::Season(i).Shelf <= 0) continue;
		SpoiledLastNight += Pantry[i][0];
		for (int32 d = 0; d + 1 < AbyssData::MaxShelf; ++d) Pantry[i][d] = Pantry[i][d + 1];
		Pantry[i][AbyssData::MaxShelf - 1] = 0;
	}
	Bait = FMath::Max(Bait, 2);
	// a new page in the ocean ledger
	for (int32 i = 0; i < AbyssData::NumFish; ++i) { PopDawn[i] = PopCaught[i] = Pop[i]; DayKept[i] = DayReleased[i] = DayKeptBreeder[i] = 0; }
	ReefDawn = ReefHealth;
	CreditToday = DayKeptYoung = DayYoungReleased = DayOverQuota = DayClosedSpeared = 0;
	bGoalMetToday = false;
	Pending.Reset();
	RefreshFishPopulation();
	SaveGame();

	ASubmarinePawn* S = GetSub();
	ARestaurantDome* Dome = ServiceDome.Get();
	FadeTo(S, [this, S, Dome]()
	{
		Phase = EAbyssPhase::Explore;
		if (Dome) Dome->SetInteriorActive(false);
		if (S)
		{
			if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
			{
				if (PC->GetPawn() != S) PC->Possess(S);
			}
			PlaceSubAtDock();
			S->Refill();
			S->SetControlsEnabled(true);
		}
		if (ARestaurantWalker* Wk = Walker.Get())
		{
			Wk->SetActorHiddenInGame(true);
			Wk->SetActorEnableCollision(false);
		}
	});
	if (SpoiledLastNight > 0)
		ShowToast(FString::Printf(TEXT("Day %d - %d fresh garnishes spoiled overnight. Calm catches sell as PRIME."), Day, SpoiledLastNight), FLinearColor(1.f, 0.8f, 0.5f), 6.f);
	else
	{
		FString Goal;
		OceanGoal(Goal);
		ShowToast(FString(LOCS("Day ", "第 ")) + FString::FromInt(Day) + LOCS(" - ", " 天 - ") + Goal, FLinearColor(0.6f, 0.95f, 1.f), 6.f);
	}
}

void AAbyssGameMode::DebugJumpToRestaurant()
{
	if (Phase != EAbyssPhase::Explore) return;
	Stock[0] = FMath::Max(Stock[0], 4);
	Stock[1] = FMath::Max(Stock[1], 3);
	Stock[2] = FMath::Max(Stock[2], 1);
	Prime[0] = FMath::Max(Prime[0], 2);
	Prime[1] = FMath::Max(Prime[1], 1);
	Prime[2] = FMath::Max(Prime[2], 1);
	Live[0] = FMath::Max(Live[0], 3);
	Live[1] = FMath::Max(Live[1], 2);
	UE_LOG(LogAbyss, Log, TEXT("DebugJumpToRestaurant"));
	EnterRestaurant(false);
}

void AAbyssGameMode::TickAutoTest(float Dt)
{
	AutoTestTime += Dt;
	// test helper: walk the chef to whichever station the current cooking step needs
	if (ServiceDome.IsValid() && ServiceDome->Kitchen.bActive && Walker.IsValid())
	{
		const FVector St = ServiceDome->GetStationLocation(ServiceDome->Kitchen.Step);
		if (FVector::Dist2D(St, Walker->GetActorLocation()) > 150.f)
			Walker->SetActorLocation(St + FVector(0.f, 0.f, 100.f), false, nullptr, ETeleportType::TeleportPhysics);
	}
	static bool bSideView = false;
	if (!bSideView && AutoTestTime > 2.f)
	{
		bSideView = true;
		if (ASubmarinePawn* S = Sub.Get())
		{
			if (AController* C = S->GetController()) C->SetControlRotation(FRotator(-10.f, S->GetActorRotation().Yaw + 80.f, 0.f));
		}
	}
	auto Shot = [](const TCHAR* Name)
	{
		const FString Path = FPaths::ProjectSavedDir() / TEXT("AutoTest") / Name;
		FScreenshotRequest::RequestScreenshot(Path, true, false);
		UE_LOG(LogAbyss, Log, TEXT("AutoTest screenshot -> %s"), *Path);
	};
	auto LogState = [this](const TCHAR* Tag)
	{
		APawn* P = UGameplayStatics::GetPlayerPawn(this, 0);
		TArray<ARestaurantCustomer*> Q;
		int32 Remaining = 0;
		bool bNight = false;
		if (ARestaurantDome* D = ServiceDome.Get())
		{
			D->GetQueue(Q);
			Remaining = D->GetRemaining();
			bNight = D->IsNightActive();
		}
		UE_LOG(LogAbyss, Log, TEXT("AutoTest[%s] t=%.1f phase=%d pawn=%s loc=%s queue=%d remaining=%d night=%d nearKitchen=%d cooking=%d money=%d stock=%d/%d/%d"),
			Tag, AutoTestTime, (int32)Phase, P ? *P->GetClass()->GetName() : TEXT("none"), P ? *P->GetActorLocation().ToCompactString() : TEXT("-"),
			Q.Num(), Remaining, bNight ? 1 : 0, IsNearKitchen() ? 1 : 0, ServiceDome.IsValid() && ServiceDome->IsCooking() ? 1 : 0,
			Money, Stock[0], Stock[1], Stock[2]);
	};

	// close look at the exterior dome from outside the glass (between the explore shot and the restaurant jump)
	if (AutoTestStep == 6 && AutoTestTime >= 25.4f && !bAutoTestOutsidePosed && DockDome.IsValid())
	{
		bAutoTestOutsidePosed = true;
		const FVector C = DockDome->GetActorLocation();
		const FVector CamLoc = C + FVector(-(DockDome->Radius + 800.f), -600.f, 900.f);
		if (ACameraActor* Cam = GetWorld()->SpawnActor<ACameraActor>(CamLoc, (C + FVector(0.f, 0.f, 200.f) - CamLoc).Rotation()))
		{
			Cam->GetCameraComponent()->SetFieldOfView(80.f);
			if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0)) PC->SetViewTarget(Cam);
		}
	}
	if (AutoTestStep == 6 && AutoTestTime >= 26.2f && !bAutoTestOutsideShot)
	{
		bAutoTestOutsideShot = true;
		Shot(TEXT("01b_outside.png"));
	}
	// aerial overview of the open-plan restaurant (after the service, before the ending)
	if (AutoTestStep == 16 && AutoTestTime >= 45.55f && !bAutoTestAerialPosed && ServiceDome.IsValid())
	{
		bAutoTestAerialPosed = true;
		const FVector C = ServiceDome->GetActorLocation();
		const FVector CamLoc = C + FVector(-2600.f, -2600.f, 2300.f);
		if (ACameraActor* Cam = GetWorld()->SpawnActor<ACameraActor>(CamLoc, (C - CamLoc).Rotation()))
		{
			Cam->GetCameraComponent()->SetFieldOfView(75.f);
			if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0)) PC->SetViewTarget(Cam);
		}
	}
	if (AutoTestStep == 16 && AutoTestTime >= 45.85f && !bAutoTestAerialShot)
	{
		bAutoTestAerialShot = true;
		Shot(TEXT("06b_aerial.png"));
	}
	// straight-down plan view of the dining room (no HUD): the base picture for layout work
	{
		static bool bTopPosed = false, bTopShot = false, bTopDone = false;
		APlayerController* PCT = UGameplayStatics::GetPlayerController(this, 0);
		if (AutoTestStep == 16 && AutoTestTime >= 45.9f && !bTopPosed && ServiceDome.IsValid() && PCT)
		{
			bTopPosed = true;
			const FVector C = ServiceDome->GetActorLocation();
			// +Y of the room (the entrance side) is up in the picture, the kitchen is at the bottom
			if (ACameraActor* Cam = GetWorld()->SpawnActor<ACameraActor>(C + FVector(0.f, 0.f, 2050.f), FRotator(-90.f, 90.f, 0.f)))
			{
				Cam->GetCameraComponent()->SetFieldOfView(120.f);
				Cam->GetCameraComponent()->SetConstraintAspectRatio(false);
				PCT->SetViewTarget(Cam);
			}
			if (AHUD* Hd = PCT->GetHUD()) Hd->bShowHUD = false;
		}
		if (AutoTestStep >= 16 && AutoTestTime >= 46.3f && bTopPosed && !bTopShot) { bTopShot = true; Shot(TEXT("06e_topdown.png")); }
		if (AutoTestTime >= 46.5f && bTopShot && !bTopDone && PCT) { bTopDone = true; if (AHUD* Hd = PCT->GetHUD()) Hd->bShowHUD = true; }
	}
	if (AutoTestStep == 8 && AutoTestTime >= 33.1f && !bAutoTestBookPosed)
	{
		bAutoTestBookPosed = true;
		if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
		{
			if (AAbyssHUD* Hd = PC->GetHUD<AAbyssHUD>()) Hd->bRecipeBook = true;
		}
	}
	if (AutoTestStep == 8 && AutoTestTime >= 33.2f && !bAutoTestBookShot)
	{
		bAutoTestBookShot = true;
		Shot(TEXT("06c_recipes.png"));
	}
	if (AutoTestStep == 8 && AutoTestTime >= 33.9f && bAutoTestBookShot)
	{
		if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
		{
			if (AAbyssHUD* Hd = PC->GetHUD<AAbyssHUD>()) Hd->bRecipeBook = false;
		}
	}
	{
		static bool bTutOn = false, bTutShot = false, bTutOff = false;
		if (AutoTestStep == 5 && AutoTestTime >= 24.25f && !bTutOn) { bTutOn = true; bTutorial = true; TutStep = 0; }
		if (AutoTestStep == 5 && AutoTestTime >= 24.5f && !bTutShot) { bTutShot = true; Shot(TEXT("01f_tutorial.png")); }
		if (AutoTestTime >= 24.7f && bTutShot && !bTutOff) { bTutOff = true; bTutorial = false; }
	}
	// close-ups of the three fish (and the grouper's den) between the diver shots and the explore shot
	{
		static int32 FishShot = 0;
		const float T0 = 16.f + FishShot / 2 * 2.4f;
		if (AutoTestStep == 5 && FishShot < 6 && AutoTestTime >= T0 + (FishShot % 2) * 1.2f)
		{
			const EFishType Want = (EFishType)(FishShot / 2);
			if (FishShot % 2 == 0)
			{
				ACatchableFish* Pick = nullptr;
				for (TActorIterator<ACatchableFish> It(GetWorld()); It; ++It) if (It->Type == Want && It->IsCatchable()) { Pick = *It; break; }
				if (Pick)
				{
					const FVector F = Pick->GetActorLocation();
					const FVector Side = FRotationMatrix(Pick->GetActorRotation()).GetUnitAxis(EAxis::Y);
					const float Dist = Want == EFishType::Yellowtail ? 420.f : Want == EFishType::Tuna ? 520.f : 900.f;
					const FVector CamLoc = F + Side * Dist + Pick->GetActorForwardVector() * (Want == EFishType::Tuna ? 500.f : 60.f) + FVector(0.f, 0.f, Want == EFishType::Grouper ? 260.f : 60.f);
					const FVector Look = Want == EFishType::Grouper ? Pick->GetDen() + FVector(0.f, 0.f, 80.f) : F + Pick->GetActorForwardVector() * (Want == EFishType::Tuna ? 380.f : 0.f);
					if (ACameraActor* Cam = GetWorld()->SpawnActor<ACameraActor>(CamLoc, (Look - CamLoc).Rotation()))
					{
						Cam->GetCameraComponent()->SetFieldOfView(70.f);
						Cam->GetCameraComponent()->SetConstraintAspectRatio(false);
						// a little light so the model reads in the dark water
						if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0)) PC->SetViewTarget(Cam);
						if (ASubmarinePawn* Sb = Sub.Get()) Sb->SetActorLocation(CamLoc - (Look - CamLoc).GetSafeNormal() * 500.f + FVector(0.f, 0.f, 150.f), false, nullptr, ETeleportType::TeleportPhysics);
						if (ASubmarinePawn* Sb = Sub.Get()) { Sb->SetActorRotation((Look - Sb->GetActorLocation()).Rotation()); if (AController* C = Sb->GetController()) C->SetControlRotation((Look - Sb->GetActorLocation()).Rotation()); }
					}
					UE_LOG(LogAbyss, Log, TEXT("AutoTest fish %d at %s alarm=%.2f"), (int32)Want, *F.ToCompactString(), Pick->Alarm);
				}
			}
			else
			{
				static const TCHAR* Names[] = { TEXT("01c_fish_yellowtail.png"), TEXT("01d_fish_tuna.png"), TEXT("01e_fish_grouper.png") };
				Shot(Names[FishShot / 2]);
				// where the fish's nose points on screen vs where it is going (heading check)
				if (APlayerController* PCF = UGameplayStatics::GetPlayerController(this, 0))
				{
					for (TActorIterator<ACatchableFish> It(GetWorld()); It; ++It)
					{
						if (It->Type != (EFishType)(FishShot / 2) || !It->IsCatchable()) continue;
						FVector2D A, Fw, Vl;
						const FVector P = It->GetActorLocation();
						if (PCF->ProjectWorldLocationToScreen(P, A) && PCF->ProjectWorldLocationToScreen(P + It->GetActorForwardVector() * 60.f, Fw) && PCF->ProjectWorldLocationToScreen(P + It->GetSwimVelocity().GetSafeNormal() * 60.f, Vl))
							UE_LOG(LogAbyss, Log, TEXT("AutoTest heading %d: at %s  forward-> %s  velocity-> %s  speed %.0f"), FishShot / 2, *A.ToString(), *Fw.ToString(), *Vl.ToString(), It->GetSwimVelocity().Size());
						break;
					}
				}
			}
			++FishShot;
		}
		if (AutoTestStep == 5 && FishShot == 6 && AutoTestTime >= 24.2f)
		{
			++FishShot;
			PlaceSubAtDock();
			if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0)) PC->SetViewTarget(PC->GetPawn());
		}
	}
	// the before-opening screen, then open the doors
	if (AutoTestStep == 7 && AutoTestTime >= 28.6f && !bAutoTestPrepShot && Phase == EAbyssPhase::Prep)
	{
		bAutoTestPrepShot = true;
		Shot(TEXT("02p_prep.png"));
	}
	{
		static bool bAquaTab = false, bAquaShot = false;
		if (AutoTestStep == 7 && AutoTestTime >= 29.4f && !bAquaTab && Phase == EAbyssPhase::Prep) { bAquaTab = true; PrepTab = 1; }
		if (AutoTestStep == 7 && AutoTestTime >= 30.f && !bAquaShot && Phase == EAbyssPhase::Prep) { bAquaShot = true; Shot(TEXT("02q_aquarium.png")); }
	}
	if (AutoTestStep == 7 && AutoTestTime >= 30.6f && Phase == EAbyssPhase::Prep) OpenRestaurant();
	// summary screen shot, then the ending
	if (AutoTestStep == 17 && AutoTestTime >= 46.6f && !bAutoTestSummaryShot)
	{
		bAutoTestSummaryShot = true;
		Shot(TEXT("06d_summary.png"));
	}
	if (AutoTestStep == 17 && AutoTestTime >= 46.8f && Phase == EAbyssPhase::Summary)
	{
		Phase = EAbyssPhase::Ending;
		EndingTime = 0.f;
	}
	// swim forward before the second diver shot so the swim clip shows
	if ((AutoTestStep == 2 || AutoTestStep == 3) && Diver.IsValid())
	{
		Diver->AddMovementInput(FVector(1.f, 0.f, 0.f), 1.f);
	}
	// front view of the chef model (between steps 7 and 8)
	if (AutoTestStep == 8 && AutoTestTime >= 33.3f && AutoTestTime < 34.5f && !bAutoTestChefPosed)
	{
		bAutoTestChefPosed = true;
		if (ARestaurantDome* D = ServiceDome.Get())
		{
			if (APawn* P = UGameplayStatics::GetPlayerPawn(this, 0))
			{
				P->SetActorLocationAndRotation(D->GetActorLocation() + FVector(430.f, 150.f, 100.f), FRotator(0.f, 0.f, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
				if (AController* C = P->GetController()) C->SetControlRotation(FRotator(-10.f, 180.f, 0.f));
			}
		}
	}
	if (AutoTestStep == 8 && AutoTestTime >= 34.5f && !bAutoTestChefShot)
	{
		bAutoTestChefShot = true;
		Shot(TEXT("02b_chef.png"));
	}
	// 3D kitchen with the user's stove + prep table models
	if (AutoTestStep == 8 && AutoTestTime >= 34.0f && !bAutoTestKitchenShot && ServiceDome.IsValid())
	{
		bAutoTestKitchenShot = true;
		// both models stand 95 cm behind the cook's spots (-Y in dome space); look at them from the cook's side
		const FVector A = ServiceDome->GetStationLocation(EKitchenStep::Slice), B = ServiceDome->GetStationLocation(EKitchenStep::Cook);
		const FTransform DT = ServiceDome->GetActorTransform();
		(void)A; (void)B;
		const FVector Mid = DT.TransformPosition(FVector(0.f, -60.f, 90.f));
		const FVector CamLoc = DT.TransformPosition(FVector(-880.f, 1050.f, 640.f));
		if (ACameraActor* Cam = GetWorld()->SpawnActor<ACameraActor>(CamLoc, (Mid - CamLoc).Rotation()))
		{
			Cam->GetCameraComponent()->SetFieldOfView(75.f);
			if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0)) PC->SetViewTarget(Cam);
		}
	}
	if (AutoTestStep == 8 && AutoTestTime >= 34.4f && !bAutoTestKitchenShot2)
	{
		bAutoTestKitchenShot2 = true;
		Shot(TEXT("02d_kitchen3d.png"));
	}
	if (AutoTestStep == 8 && AutoTestTime >= 34.55f && bAutoTestKitchenShot2 && !bAutoTestKitchenBack)
	{
		bAutoTestKitchenBack = true;
		if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0)) PC->SetViewTarget(PC->GetPawn());
	}
	if (AutoTestStep == 16 && AutoTestTime >= 45.2f && !bAutoTestPropsPosed)
	{
		bAutoTestPropsPosed = true;
		// close-up of a seated guest
		if (ARestaurantDome* D = ServiceDome.Get())
		{
			TArray<ARestaurantCustomer*> All;
			D->GetCustomers(All);
			ARestaurantCustomer* C = nullptr;
			for (ARestaurantCustomer* X : All) if (!C || X->State == ECustomerState::Eating) C = X;
			if (C)
			{
				const FVector G = C->GetActorLocation() + FVector(0.f, 0.f, 80.f);
				const FVector ToCenter = (D->GetActorLocation() - G).GetSafeNormal2D();
				const FVector CamLoc = G + ToCenter * 230.f + FVector(0.f, 0.f, 70.f);
				if (ACameraActor* Cam = GetWorld()->SpawnActor<ACameraActor>(CamLoc, (G - CamLoc).Rotation()))
				{
					Cam->GetCameraComponent()->SetFieldOfView(55.f);
					if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0)) PC->SetViewTarget(Cam);
				}
			}
		}
	}
	if (AutoTestStep == 16 && AutoTestTime >= 45.45f && !bAutoTestPropsShot)
	{
		bAutoTestPropsShot = true;
		Shot(TEXT("02c_guest.png"));
		if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0)) PC->SetViewTarget(PC->GetPawn());
	}

	const float Steps[] = { 8.f, 11.f, 12.f, 12.3f, 15.f, 25.f, 27.f, 33.f, 35.f, 36.f, 37.f, 38.5f, 41.f, 43.f, 44.f, 45.f, 46.f, 48.f };
	if (AutoTestStep >= UE_ARRAY_COUNT(Steps) || AutoTestTime < Steps[AutoTestStep]) return;
	switch (AutoTestStep++)
	{
	case 0:
		ExitSubToDive();
		if (ADiverPawn* Dv = Diver.Get())
		{
			Dv->bFreezeRotation = true;
			Dv->SetActorRotation(FRotator(0.f, 0.f, 0.f));
			if (AController* C = Dv->GetController()) C->SetControlRotation(FRotator(-15.f, 110.f, 0.f));
		}
		// ocean ledger: a day's catch with one over quota and a juvenile still in the net
		for (int32 k = 0; k < 5; ++k) AddFish(EFishType::Yellowtail, k < 3, true, 1, true);
		AddFish(EFishType::Tuna, true, true, 1, true);
		AddFish(EFishType::Yellowtail, false, true, 0, false);
		break;
	case 1: Shot(TEXT("00a_diver.png")); break;
	case 2: ReleaseLast(); break;
	case 3: Shot(TEXT("00b_diver2.png")); break;
	case 4: ReturnDiverToSub(false); RestaurantTier = 2; break;
	case 5: LogState(TEXT("explore")); Shot(TEXT("01_explore.png")); break;
	case 6:
		DebugJumpToRestaurant();
		Money += 300;
		for (int32 k = 0; k < 4; ++k) { BuySeason((int32)ESeason::Soy); BuySeason((int32)ESeason::Chili); BuySeason((int32)ESeason::Yuzu); }
		BuySeason((int32)ESeason::Saffron); BuySeason((int32)ESeason::Urchin); BuyBait();
		MenuMain[0] = (int32)ESeason::Soy; MenuSide[0] = (int32)ESeason::Yuzu;
		MenuMain[1] = (int32)ESeason::Chili;
		MenuMain[2] = (int32)ESeason::Saffron; MenuSide[2] = (int32)ESeason::Urchin;
		MenuMain[4] = (int32)ESeason::Soy;
		PrepMouse = FVector2D(900.f, 300.f);
		TankAdd(0); TankAdd(0); TankAdd(1);
		Studied[0] = 2;
		break;
	case 7: LogState(TEXT("inside")); Shot(TEXT("02_restaurant.png")); break;
	case 8:
		if (ARestaurantDome* D = ServiceDome.Get()) D->DebugTakeAllOrders();
		// walk the chef to the kitchen counter
		if (ARestaurantDome* D = ServiceDome.Get())
		{
			if (APawn* P = UGameplayStatics::GetPlayerPawn(this, 0))
			{
				P->SetActorLocation(D->GetStationLocation(EKitchenStep::Slice) + FVector(0.f, 0.f, 100.f), false, nullptr, ETeleportType::TeleportPhysics);
			}
		}
		LogState(TEXT("at-kitchen"));
		break;
	case 9:
		RestaurantInteract();   // opens the counter
		if (ARestaurantDome* D = ServiceDome.Get())
		{
			// pick a teppanyaki ticket if there is one so the pans get exercised
			TArray<ARestaurantCustomer*> Q;
			D->GetQueue(Q);
			for (int32 q = 0; q < Q.Num(); ++q) if (AbyssRecipes::Get(Q[q]->Dish).bCook) { D->Counter.SelectTicket(q, D); break; }
			for (ARestaurantCustomer* C : Q) UE_LOG(LogAbyss, Log, TEXT("AutoTest order: dish=%d taste=%d"), C->Dish, (int32)C->Taste);
		}
		LogState(TEXT("started"));
		Shot(TEXT("03_slice.png"));
		break;
	case 10:
		if (ARestaurantDome* D = ServiceDome.Get())
		{
			D->Counter.DebugPrepare(D, 0.62f);
			D->Counter.Mouse = FVector2D(800.f, 600.f);
			// for the screenshot: something on both burners so the pan and the pot pictures are checked every run
			FKitchenCounter& KC = D->Counter;
			if (!KC.Pot.Busy())
			{
				KC.Pot.Added = { ECItem::Kelp, ECItem::Sashimi, ECItem::Greens };
				KC.Pot.AddedT = { 0.f, 3.2f, 7.f };
				KC.Pot.Scores = { 100.f, 100.f, 100.f };
				KC.Pot.Fish.Kind = ECItem::Sashimi; KC.Pot.Fish.Fish = 0;
				KC.Pot.T = 8.5f;
			}
			if (!KC.Pans[0].Busy())
			{
				KC.Pans[0].Item.Kind = ECItem::Steak; KC.Pans[0].Item.Fish = 1;
				KC.Pans[0].Done = 0.6f; KC.Pans[0].bFlipped = true; KC.Pans[0].Sear = 1.f;
			}
		}
		LogState(TEXT("sliced"));
		break;
	case 11: Shot(TEXT("04_cook_or_plate.png")); LogState(TEXT("step2")); break;
	case 12:
		if (ARestaurantDome* D = ServiceDome.Get()) D->Counter.Pans[0].Done = 0.86f;
		LogState(TEXT("cooked"));
		break;
	case 13:
		if (ARestaurantDome* D = ServiceDome.Get())
		{
			D->Counter.DebugPlate(D);
			D->Counter.Drag.Kind = ECItem::Lemon;
			D->Counter.Mouse = FVector2D(1100.f, 560.f);
		}
		Shot(TEXT("05_plate.png"));
		LogState(TEXT("plate"));
		break;
	case 14:
		if (ARestaurantDome* D = ServiceDome.Get()) { D->Counter.Drag = FCItem(); D->Counter.Serve(D); }
		LogState(TEXT("served"));
		break;
	case 15:
		// walk the plate to the guest and serve it
		if (ARestaurantDome* D = ServiceDome.Get())
		{
			if (ARestaurantCustomer* T = D->GetCarryTarget())
			{
				if (APawn* P = UGameplayStatics::GetPlayerPawn(this, 0))
				{
					const FVector To = (T->GetActorLocation() - D->GetActorLocation()).GetSafeNormal2D();
					P->SetActorLocation(T->GetActorLocation() - To * 150.f + FVector(0.f, 0.f, 100.f), false, nullptr, ETeleportType::TeleportPhysics);
				}
				RestaurantInteract();
			}
		}
		Shot(TEXT("06_after.png")); LogState(TEXT("after"));
		break;
	case 16: Phase = EAbyssPhase::Summary; CloseOceanDay(); break;
	case 17: Shot(TEXT("07_ending.png")); FPlatformMisc::RequestExit(false); break;
	}
}

// ------------------------------------------------------------------ save game

namespace { const TCHAR* GSaveSlot = TEXT("AbyssDining"); }

void AAbyssGameMode::SaveGame()
{
	if (bAutoTest) return;
	UAbyssSave* S = Cast<UAbyssSave>(UGameplayStatics::CreateSaveGameObject(UAbyssSave::StaticClass()));
	if (!S) return;
	S->Money = Money; S->Day = Day;
	S->Stock.Append(Stock, AbyssData::NumFish); S->Prime.Append(Prime, AbyssData::NumFish); S->Live.Append(Live, AbyssData::NumFish);
	S->BatteryLevel = BatteryLevel; S->LightLevel = LightLevel; S->OxygenLevel = OxygenLevel; S->RestaurantTier = RestaurantTier;
	S->Satisfaction = Satisfaction; S->LifetimeServed = LifetimeServed; S->bEndingShown = bEndingShown;
	for (int32 i = 0; i < AbyssData::NumSeason; ++i) for (int32 d = 0; d < AbyssData::MaxShelf; ++d) S->Pantry.Add(Pantry[i][d]);
	S->MenuMain.Append(MenuMain, AbyssData::NumDishes); S->MenuSide.Append(MenuSide, AbyssData::NumDishes);
	S->Bait = Bait;
	for (const FTankFish& T : Tank) { S->TankType.Add((uint8)T.Type); S->TankPrime.Add(T.bPrime); }
	S->TankSlots = TankSlots;
	S->Studied.Append(Studied, AbyssData::NumFish);
	S->Pop.Append(Pop, AbyssData::NumFish);
	S->ReefHealth = ReefHealth;
	S->OceanCredit = OceanCredit;
	UGameplayStatics::SaveGameToSlot(S, GSaveSlot, 0);
	UE_LOG(LogAbyss, Log, TEXT("Saved: day %d, money %d"), Day, Money);
}

bool AAbyssGameMode::LoadGame()
{
	if (bAutoTest || !UGameplayStatics::DoesSaveGameExist(GSaveSlot, 0)) return false;
	const UAbyssSave* S = Cast<UAbyssSave>(UGameplayStatics::LoadGameFromSlot(GSaveSlot, 0));
	if (!S || S->Stock.Num() != AbyssData::NumFish || S->Pantry.Num() != AbyssData::NumSeason * AbyssData::MaxShelf
		|| S->MenuMain.Num() != AbyssData::NumDishes || S->MenuSide.Num() != AbyssData::NumDishes) return false;
	Money = S->Money; Day = FMath::Max(1, S->Day);
	for (int32 i = 0; i < AbyssData::NumFish; ++i)
	{
		Stock[i] = FMath::Max(0, S->Stock[i]);
		Prime[i] = S->Prime.IsValidIndex(i) ? FMath::Clamp(S->Prime[i], 0, Stock[i]) : 0;
		Live[i] = S->Live.IsValidIndex(i) ? FMath::Clamp(S->Live[i], 0, Stock[i]) : 0;
		Studied[i] = S->Studied.IsValidIndex(i) ? S->Studied[i] : 0;
	}
	BatteryLevel = S->BatteryLevel; LightLevel = S->LightLevel; OxygenLevel = S->OxygenLevel; RestaurantTier = FMath::Clamp(S->RestaurantTier, 0, 2);
	Satisfaction = S->Satisfaction; LifetimeServed = S->LifetimeServed; bEndingShown = S->bEndingShown;
	for (int32 i = 0; i < AbyssData::NumSeason; ++i) for (int32 d = 0; d < AbyssData::MaxShelf; ++d) Pantry[i][d] = FMath::Max(0, S->Pantry[i * AbyssData::MaxShelf + d]);
	for (int32 i = 0; i < AbyssData::NumDishes; ++i)
	{
		MenuMain[i] = FMath::Clamp(S->MenuMain[i], 0, AbyssData::NumSeason - 1);
		MenuSide[i] = FMath::Clamp(S->MenuSide[i], 0, AbyssData::NumSeason - 1);
	}
	Bait = FMath::Clamp(S->Bait, 0, MaxBait);
	TankSlots = FMath::Clamp(S->TankSlots, 3, MaxTankSlots);
	Tank.Reset();
	for (int32 i = 0; i < S->TankType.Num() && i < TankSlots; ++i)
	{
		FTankFish T;
		T.Type = (EFishType)FMath::Clamp((int32)S->TankType[i], 0, AbyssData::NumFish - 1);
		T.bPrime = S->TankPrime.IsValidIndex(i) && S->TankPrime[i];
		Tank.Add(T);
	}
	if (S->Pop.Num() == AbyssData::NumFish)
	{
		for (int32 i = 0; i < AbyssData::NumFish; ++i) PopDawn[i] = PopCaught[i] = Pop[i] = FMath::Clamp(S->Pop[i], 0.f, 100.f);
		ReefDawn = ReefHealth = FMath::Clamp(S->ReefHealth, 0.f, 100.f);
		OceanCredit = FMath::Max(0, S->OceanCredit);
	}
	RefreshFishPopulation();
	bLoadedSave = true;
	UE_LOG(LogAbyss, Log, TEXT("Loaded save: day %d, money %d"), Day, Money);
	return true;
}

void AAbyssGameMode::NewGamePressed()
{
	if (bAutoTest) return;
	if (NewGameArmed <= 0.f)
	{
		NewGameArmed = 4.f;
		ShowToast(TEXT("Press [F8] again to erase the save and start a new game"), FLinearColor(1.f, 0.6f, 0.3f), 4.f);
		return;
	}
	UGameplayStatics::DeleteGameInSlot(GSaveSlot, 0);
	UGameplayStatics::OpenLevel(this, FName(*UGameplayStatics::GetCurrentLevelName(this)));
}
