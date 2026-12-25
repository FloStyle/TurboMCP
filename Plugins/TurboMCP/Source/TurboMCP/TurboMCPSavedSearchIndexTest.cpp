// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPSavedSearchIndex.h"
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Blueprint/BlueprintSupport.h"
#include "Curves/CurveFloat.h"
#include "Dom/JsonObject.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/World.h"
#include "FindInBlueprintManager.h"
#include "GameFramework/Actor.h"
#include "Internationalization/StringTable.h"
#include "Internationalization/StringTableCore.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Math/RandomStream.h"
#include "PackageTools.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/MemoryWriter.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UObjectGlobals.h"

namespace TurboMCPSavedSearchIndexTest
{
	/** The byte form of the engine writer: FMemoryWriter, then BytesToString. */
	template <typename ValueType>
	FString Encode(ValueType Value)
	{
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes);
		Writer << Value;
		return BytesToString(Bytes.GetData(), Bytes.Num());
	}

	FString MakeTag(const FString& Table, const FString& Json, int32 Version = EFiBVersion::FIB_VER_LATEST)
	{
		return Encode(Version) + Encode(Table.Len()) + Table + Json;
	}

	FString EncodeTable(const TArray<FText>& Texts)
	{
		TMap<int32, FText> Table;
		for (const FText& Text : Texts) Table.Add(Table.Num(), Text);
		return Encode(Table);
	}

	/** Table entries 0 to 7 are the names of one graph with one node. The title is entry 8. */
	TArray<FText> NodeTexts(const FText& Title)
	{
		using FTags = FFindInBlueprintSearchTags;
		return {FTags::FiB_UberGraphs, FTags::FiB_Name, FText::FromString(TEXT("EventGraph")), FTags::FiB_Nodes,
			FTags::FiB_ClassName, FText::FromString(TEXT("K2Node_Probe")), FTags::FiB_NodeGuid,
			FText::FromString(TEXT("0123456789ABCDEF0123456789ABCDEF")), Title};
	}
	const TCHAR* const NodeJson = TEXT("{\"0\":[{\"1\":\"2\",\"3\":[{\"1\":\"8\",\"4\":\"5\",\"6\":\"7\"}]}]}");

	UK2Node_CallFunction* AddCall(UEdGraph* Graph, UClass* Class, FName Function)
	{
		UK2Node_CallFunction* Call = NewObject<UK2Node_CallFunction>(Graph);
		Call->SetFromFunction(Class->FindFunctionByName(Function));
		Graph->AddNode(Call, false, false);
		Call->CreateNewGuid();
		Call->PostPlacedNewNode();
		Call->AllocateDefaultPins();
		return Call;
	}

	/** One Blueprint with a custom event, a commented print call and an object literal. */
	UBlueprint* MakeBlueprint(const FString& PackageName, const FText& Text, UObject* Reference)
	{
		UPackage* Package = CreatePackage(*PackageName);
		UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package,
			*FPackageName::GetLongPackageAssetName(PackageName), BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		if (!Blueprint) return nullptr;
		FAssetRegistryModule::AssetCreated(Blueprint);
		UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(Blueprint, TEXT("SavedIndexGraph"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		FBlueprintEditorUtils::AddUbergraphPage(Blueprint, Graph);
		UK2Node_CustomEvent* Event = NewObject<UK2Node_CustomEvent>(Graph);
		Event->CustomFunctionName = TEXT("SavedIndexProbe");
		Graph->AddNode(Event, false, false);
		Event->CreateNewGuid();
		Event->AllocateDefaultPins();
		UK2Node_CallFunction* Print = AddCall(Graph, UKismetSystemLibrary::StaticClass(), GET_FUNCTION_NAME_CHECKED(UKismetSystemLibrary, PrintText));
		Print->NodeComment = TEXT("saved index remark");
		Print->FindPinChecked(TEXT("InText"))->DefaultTextValue = Text;
		UK2Node_CallFunction* Name = AddCall(Graph, UKismetSystemLibrary::StaticClass(), GET_FUNCTION_NAME_CHECKED(UKismetSystemLibrary, GetObjectName));
		Name->FindPinChecked(TEXT("Object"))->DefaultObject = Reference;
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
		return Blueprint;
	}

	struct FSearch
	{
		TArray<FString> Terms;
		FString Graph;
		FString NodeClass;
		bool bAny = false;
		bool bLiterals = false;

		TurboMCPSavedSearchIndex::FResult Run(FStringView Tag) const
		{
			TurboMCPSavedSearchIndex::FResult Result;
			TurboMCPSavedSearchIndex::SearchTag(Tag, {Terms, Graph, NodeClass, bAny, bLiterals}, Result);
			return Result;
		}
	};

	bool HasField(const TurboMCPSavedSearchIndex::FResult& Result, const TCHAR* Field)
	{
		return Result.Nodes.ContainsByPredicate([Field](const TurboMCPSavedSearchIndex::FNode& Node)
			{ return Node.MatchedFields.ContainsByPredicate([Field](const TCHAR* Entry) { return FCString::Strcmp(Entry, Field) == 0; }); });
	}
}

// Issue #12: the reader of the untrusted saved search tag. Each engine upgrade must run this test, because
// the tag comes from the real writer of the engine.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPSavedSearchTagTest, "TurboMCP.Read.SavedSearchTag",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPSavedSearchTagTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPSavedSearchIndexTest;
	using FResult = TurboMCPSavedSearchIndex::FResult;

	UBlueprint* Blueprint = MakeBlueprint(TEXT("/Game/Tests/SavedSearchTag_") + FGuid::NewGuid().ToString(EGuidFormats::Digits),
		INVTEXT("literal probe text"), nullptr);
	if (!TestNotNull(TEXT("Blueprint fixture"), Blueprint)) return false;
	ON_SCOPE_EXIT
	{
		FAssetRegistryModule::AssetDeleted(Blueprint);
		Blueprint->GetPackage()->SetDirtyFlag(false);
		Blueprint->ClearFlags(RF_Public | RF_Standalone);
		Blueprint->MarkAsGarbage();
	};
	const FString Tag = FFindInBlueprintSearchManager::Get().QuerySingleBlueprint(Blueprint, true).Value;
	if (!TestTrue(TEXT("The engine writes a tag"), Tag.Len() > 100)) return false;

	// The fields and the filters, on a tag of the engine writer.
	const FResult Event = FSearch{{TEXT("savedindexprobe")}}.Run(Tag);
	TestEqual(TEXT("The reader accepts the engine tag"), Event.Gap, FString());
	TestEqual(TEXT("The reader reports the tag version"), Event.TagVersion, static_cast<int32>(EFiBVersion::FIB_VER_LATEST));
	TestEqual(TEXT("A name without spaces finds the custom event"), Event.MatchedNodes, 1);
	TestTrue(TEXT("The custom event matches by its native name"), HasField(Event, TEXT("native_name")));
	if (Event.Nodes.Num() == 1)
	{
		TestEqual(TEXT("The row names the graph"), Event.Nodes[0].Graph, FString(TEXT("SavedIndexGraph")));
		TestEqual(TEXT("The row names the class"), Event.Nodes[0].NodeClass, FString(TEXT("K2Node_CustomEvent")));
		TestEqual(TEXT("The row holds a full GUID"), Event.Nodes[0].Guid.Len(), 32);
		TestFalse(TEXT("The row has a title"), Event.Nodes[0].Title.IsEmpty());
	}
	TestTrue(TEXT("A title matches"), HasField(FSearch{{TEXT("PrintText")}}.Run(Tag), TEXT("title")));
	TestTrue(TEXT("A comment matches"), HasField(FSearch{{TEXT("index remark")}}.Run(Tag), TEXT("comment")));
	TestTrue(TEXT("A class matches"), HasField(FSearch{{TEXT("K2Node_CallFunction")}}.Run(Tag), TEXT("class")));
	TestTrue(TEXT("A pin name matches"), HasField(FSearch{{TEXT("In Text")}}.Run(Tag), TEXT("pin_name")));
	TestEqual(TEXT("A literal needs its option"), FSearch{{TEXT("literal probe")}}.Run(Tag).MatchedNodes, 0);
	TestTrue(TEXT("A literal matches with its option"), HasField(FSearch{{TEXT("literal probe")}, TEXT(""), TEXT(""), false, true}.Run(Tag), TEXT("default_text")));
	TestEqual(TEXT("Mode all needs every term in one node"), FSearch{{TEXT("savedindexprobe"), TEXT("index remark")}}.Run(Tag).MatchedNodes, 0);
	TestEqual(TEXT("Mode any needs one term"), FSearch{{TEXT("savedindexprobe"), TEXT("index remark")}, TEXT(""), TEXT(""), true}.Run(Tag).MatchedNodes, 2);
	TestEqual(TEXT("The graph filter ignores case"), FSearch{{TEXT("savedindexprobe")}, TEXT("savedindexgraph")}.Run(Tag).MatchedNodes, 1);
	TestEqual(TEXT("Another graph has no match"), FSearch{{TEXT("savedindexprobe")}, TEXT("EventGraph")}.Run(Tag).MatchedNodes, 0);
	TestEqual(TEXT("A class path filters by its name"), FSearch{{TEXT("savedindexprobe")}, TEXT(""), TEXT("/Script/BlueprintGraph.K2Node_CustomEvent")}.Run(Tag).MatchedNodes, 1);
	TestEqual(TEXT("Another class has no match"), FSearch{{TEXT("savedindexprobe")}, TEXT(""), TEXT("K2Node_Event")}.Run(Tag).MatchedNodes, 0);

	// Text types, written by the engine.
	auto RunTitle = [](const FText& Title, const TCHAR* Word)
	{
		return FSearch{{Word}}.Run(MakeTag(EncodeTable(NodeTexts(Title)), NodeJson));
	};
	const FTextFormat Named = FTextFormat(FText::FromString(TEXT("Get {VarName} now")));
	FFormatNamedArguments Arguments;
	Arguments.Add(TEXT("VarName"), FText::Format(FText::FromString(TEXT("Inner {0}")), FText::FromString(TEXT("Health"))));
	TestEqual(TEXT("A nested format title matches as displayed"), RunTitle(FText::Format(Named, Arguments), TEXT("get inner health now")).MatchedNodes, 1);
	TestEqual(TEXT("A number argument matches"), RunTitle(FText::Format(FText::FromString(TEXT("Then {0}")), 42), TEXT("then 42")).MatchedNodes, 1);
	TestEqual(TEXT("A transform matches"), RunTitle(FText::FromString(TEXT("Shout")).ToUpper(), TEXT("shout")).MatchedNodes, 1);
	TestEqual(TEXT("A wide string matches"), RunTitle(FText::FromString(FString::Printf(TEXT("caf%c probe"), TCHAR(0xE9))), TEXT("probe")).MatchedNodes, 1);
	// The missing table keeps the case small. The engine reports it when the test makes the text.
	AddExpectedErrorPlain(TEXT("Failed to find string table entry"), EAutomationExpectedErrorFlags::Contains, -1);
	const FString StringTableGap = RunTitle(FText::FromStringTable(TEXT("/Game/Tests/NoSuchTable.NoSuchTable"), TEXT("Key"),
		EStringTableLoadingPolicy::Find), TEXT("probe")).Gap;
	TestEqual(TEXT("A string table text is refused"), StringTableGap, FString(TEXT("text type: string table entry")));
	TestEqual(TEXT("An unknown text type is refused"), RunTitle(FText::AsNumber(7), TEXT("probe")).Gap, FString(TEXT("text type: 4")));

	// The older layouts, byte by byte: the engine writes only its newest one.
	auto OldEntry = [](int32 Index, const TCHAR* Source)
	{
		return Encode(Index) + Encode(uint32(0)) + Encode(int8(0)) + Encode(FString(TEXT("Space"))) + Encode(FString(TEXT("Key"))) + Encode(FString(Source));
	};
	FString OldTable = Encode(int32(9));
	const TCHAR* const OldNames[] = {TEXT("Uber"), TEXT("Name"), TEXT("EventGraph"), TEXT("Nodes"), TEXT("ClassName"),
		TEXT("K2Node_Probe"), TEXT("NodeGuid"), TEXT("0123")};
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(OldNames); ++Index) OldTable += OldEntry(Index, OldNames[Index]);
	TestEqual(TEXT("A table without developer notes is readable"),
		FSearch{{TEXT("old title")}}.Run(MakeTag(OldTable + OldEntry(8, TEXT("Old Title")), NodeJson, EFiBVersion::FIB_VER_INTERFACE_GRAPHS)).MatchedNodes, 1);
	// An empty text of the oldest layout ends at its type.
	const FString OldestTable = OldTable + Encode(int32(8)) + Encode(uint32(0)) + Encode(int8(-1));
	TestEqual(TEXT("A table of the oldest layout is readable"), FSearch{{TEXT("k2node_probe")}}.Run(MakeTag(OldestTable, NodeJson)).MatchedNodes, 1);

	// Damaged input. Every case must answer a gap and no match.
	const FSearch Probe{{TEXT("probe")}, TEXT(""), TEXT(""), true, true};
	auto Refused = [this, &Probe](const TCHAR* What, const FString& Input)
	{
		const FResult Result = Probe.Run(Input);
		TestFalse(What, Result.Gap.IsEmpty());
		TestTrue(What, Result.MatchedNodes == 0 && Result.Nodes.IsEmpty());
	};
	const FString Table = EncodeTable(NodeTexts(FText::FromString(TEXT("probe title"))));
	TestEqual(TEXT("The base case of the damaged input is readable"), Probe.Run(MakeTag(Table, NodeJson)).MatchedNodes, 1);
	Refused(TEXT("An empty tag"), FString());
	for (const int32 Version : {-1, 0, static_cast<int32>(EFiBVersion::FIB_VER_LATEST) + 1, MAX_int32, MIN_int32})
		Refused(TEXT("A bad version"), MakeTag(Table, NodeJson, Version));
	for (const int32 Size : {-1, MIN_int32, MAX_int32, Table.Len() + 100000, 0, Table.Len() - 1, Table.Len() + 1})
		Refused(TEXT("A bad table size"), Encode(static_cast<int32>(EFiBVersion::FIB_VER_LATEST)) + Encode(Size) + Table + NodeJson);
	for (const int32 Count : {-1, MIN_int32, MAX_int32, 8, 10})
		Refused(TEXT("A bad entry count"), MakeTag(Encode(Count) + Table.RightChop(4), NodeJson));
	const FString TextHead = Encode(int32(1)) + Encode(int32(0)) + Encode(uint32(0));
	for (const int32 Length : {-1, 2, MAX_int32, MIN_int32, MIN_int32 + 1})
		Refused(TEXT("A bad string length"), MakeTag(TextHead + Encode(int8(-1)) + Encode(true) + Encode(Length), TEXT("{}")));
	Refused(TEXT("A character above one byte"), MakeTag(FString::ChrN(Table.Len(), TCHAR(0x4E00)), NodeJson));
	const FString FormatHead = TextHead + Encode(int8(2)) + Encode(uint32(0)) + Encode(int8(-1)) + Encode(false);
	for (const int32 Count : {-1, MAX_int32, 65}) Refused(TEXT("A bad argument count"), MakeTag(FormatHead + Encode(Count), TEXT("{}")));
	FString Nested = Encode(int32(1)) + Encode(int32(0));
	const FString NestedLevel = Encode(uint32(0)) + Encode(int8(1));
	for (int32 Level = 0; Level < 100000; ++Level) Nested += NestedLevel;
	Refused(TEXT("Deep nested texts"), MakeTag(Nested, TEXT("{}")));
	TestEqual(TEXT("An open brace stays as text"), RunTitle(FText::Format(FText::FromString(TEXT("{0} `{{0}")), INVTEXT("probe")), TEXT("{probe")).MatchedNodes, 1);
	// Two levels give 64 * 64 copies of the argument. The cut result keeps its start.
	FString Repeats;
	for (int32 Index = 0; Index < 64; ++Index) Repeats += TEXT("{0}");
	const FText Inner = FText::Format(FText::FromString(Repeats), FText::FromString(TEXT("probe ")));
	const FText Outer = FText::Format(FText::FromString(Repeats + TEXT("tail")), Inner);
	TestEqual(TEXT("A repeated argument keeps its start"), RunTitle(Outer, TEXT("probe probe")).MatchedNodes, 1);
	TestEqual(TEXT("A repeated argument has a limit"), RunTitle(Outer, TEXT("tail")).MatchedNodes, 0);
	for (const FString& Json : {FString(), FString(TEXT("{")), FString(TEXT("[]")), FString(TEXT("{}x")), FString(TEXT("{\"0\":\"1\",}")),
		FString(TEXT("{\"0\"")), FString(TEXT("{\"0\":")), FString(TEXT("{\"0\":\"1\\")), FString(TEXT("{\"9\":true}")), FString(TEXT("{\"99999999999999999999\":true}")),
		FString(TEXT("{\"-1\":true}")), FString(TEXT("{\"\":true}")), FString(TEXT("{\"Name\":true}")), FString(TEXT("{\"0\":[}")), FString(TEXT("{\"0\":[1 2]}")),
		TEXT("{\"0\":") + FString::ChrN(100000, TEXT('[')), FString(NodeJson).LeftChop(1), FString(NodeJson) + NodeJson})
		Refused(TEXT("Bad search text"), MakeTag(Table, Json));
	TestTrue(TEXT("Too many terms are refused"), [&Tag]
	{
		FSearch Many;
		Many.Terms.Init(TEXT("a"), 65);
		return !Many.Run(Tag).Gap.IsEmpty();
	}());

	// Each truncated form of the engine tag. The step keeps the test short. Both ends are complete.
	int32 AcceptedPrefixes = 0;
	for (int32 Length = 0; Length < Tag.Len(); Length += (Length < 256 || Length > Tag.Len() - 256) ? 1 : 13)
		AcceptedPrefixes += Probe.Run(FStringView(Tag).Left(Length)).Gap.IsEmpty() ? 1 : 0;
	TestEqual(TEXT("Every truncated tag is refused"), AcceptedPrefixes, 0);
	// Changed characters. A change inside a text stays readable, so the check is: no fault, and no match with a gap.
	FRandomStream Random(12);
	FString Damaged = Tag;
	bool bConsistent = true;
	for (int32 Round = 0; Round < 3000; ++Round)
	{
		TArray<TPair<int32, TCHAR>, TInlineAllocator<3>> Saved;
		for (int32 Change = 0; Change < 3; ++Change)
		{
			const int32 Index = Random.RandHelper(Tag.Len());
			Saved.Emplace(Index, Damaged[Index]);
			Damaged[Index] = static_cast<TCHAR>(Random.RandHelper(8) == 0 ? Random.RandRange(1, 0xFFFF) : Random.RandRange(1, 256));
		}
		const FResult Result = Probe.Run(Damaged);
		bConsistent &= Result.Gap.IsEmpty() || (Result.MatchedNodes == 0 && Result.Nodes.IsEmpty());
		for (int32 Change = Saved.Num() - 1; Change >= 0; --Change) Damaged[Saved[Change].Key] = Saved[Change].Value;
	}
	TestTrue(TEXT("A damaged tag has no match with a gap"), bConsistent && Damaged == Tag);
	return !HasAnyErrors();
}

// Issue #12: the skipped assets of a NodeFind page get candidate and gap rows, and nothing loads.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPSavedSearchPageTest, "TurboMCP.Read.SavedSearchSkippedAssets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPSavedSearchPageTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPSavedSearchIndexTest;
	if (FPlatformMisc::GetEnvironmentVariable(TEXT("TURBOMCP_RUNNER_OWNS_FIXTURES")) != TEXT("1")
		|| !FPaths::GetBaseFilename(FPaths::GetProjectFilePath()).Equals(TEXT("TurboMCPTest")))
	{
		AddError(TEXT("Saved search fixture refused: require a supervisor-owned TestProject."));
		return false;
	}
	// The unload marks the packages as deleted in the registry, and the scan shows them again.
	AddExpectedErrorPlain(TEXT("package was marked as deleted in editor"), EAutomationExpectedErrorFlags::Contains, -1);

	const FString Folder = TEXT("/Game/Tests/SavedSearch_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const FString MapName = Folder / TEXT("Map"), LinkName = Folder / TEXT("Link"), TableName = Folder / TEXT("ST_Probe"),
		CandidateName = Folder / TEXT("BP_A_Candidate"), GapName = Folder / TEXT("BP_B_StringTable"), EmptyName = Folder / TEXT("BP_C_Empty");
	const FString PackageNames[] = {MapName, LinkName, TableName, CandidateName, GapName, EmptyName};
	auto FileOf = [&MapName](const FString& Name)
	{
		return FPackageName::LongPackageNameToFilename(Name, Name == MapName
			? FPackageName::GetMapPackageExtension() : FPackageName::GetAssetPackageExtension());
	};
	auto ObjectPath = [](const FString& Name) { return Name + TEXT(".") + FPackageName::GetLongPackageAssetName(Name); };
	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	TArray<FString> Files;
	for (const FString& Name : PackageNames) Files.Add(FileOf(Name));
	ON_SCOPE_EXIT
	{
		// The folder has a new GUID, so each file in it belongs to this test.
		const FString Directory = FPackageName::LongPackageNameToFilename(Folder);
		TestTrue(TEXT("The owned fixture folder is removed"), IFileManager::Get().DeleteDirectory(*Directory, false, true));
		Registry.ScanModifiedAssetFiles(Files);
	};

	{
		UWorld::InitializationValues Values = UWorld::InitializationValues().ShouldSimulatePhysics(false).CreateNavigation(false)
			.CreateAISystem(false).CreateWorldPartition(false).EnableWorldPartitionStreaming(false);
		UWorld* World = UWorld::CreateWorld(EWorldType::Inactive, false, TEXT("Map"), CreatePackage(*MapName), true, ERHIFeatureLevel::Num, &Values);
		if (!TestNotNull(TEXT("Map fixture"), World)) return false;
		World->SetFlags(RF_Public | RF_Standalone);
		UStringTable* Table = NewObject<UStringTable>(CreatePackage(*TableName), TEXT("ST_Probe"), RF_Public | RF_Standalone);
		Table->GetMutableStringTable()->SetSourceString(TEXT("Key"), TEXT("table probe"), TEXT(""));
		// The engine refuses to save a Blueprint with a direct map reference. So each Blueprint refers to an asset
		// that a redirector to the map replaces after the save.
		UCurveFloat* Link = NewObject<UCurveFloat>(CreatePackage(*LinkName), TEXT("Link"), RF_Public | RF_Standalone);
		UBlueprint* Candidate = MakeBlueprint(CandidateName, INVTEXT("literal probe text"), Link);
		UBlueprint* Gap = MakeBlueprint(GapName, FText::FromStringTable(Table->GetStringTableId(), TEXT("Key")), Link);
		UBlueprint* Empty = MakeBlueprint(EmptyName, INVTEXT("literal probe text"), Link);
		if (!TestTrue(TEXT("Blueprint fixtures"), Candidate && Gap && Empty)) { World->DestroyWorld(false); return false; }
		FFindInBlueprintSearchManager& Manager = FFindInBlueprintSearchManager::Get();
		TArray<UPackage*> Packages;
		bool bSaved = true;
		auto Save = [&](UObject* Asset)
		{
			FSavePackageArgs SaveArgs;
			SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
			bSaved &= UPackage::SavePackage(Asset->GetPackage(), Asset, *FileOf(Asset->GetPackage()->GetName()), SaveArgs);
			Asset->GetPackage()->SetDirtyFlag(false);
			Packages.Add(Asset->GetPackage());
		};
		for (UObject* Asset : TArray<UObject*>{World, Table, Candidate, Gap, Empty})
		{
			UBlueprint* Blueprint = Cast<UBlueprint>(Asset);
			if (Blueprint && Blueprint != Empty) Manager.QuerySingleBlueprint(Blueprint, true);
			// A new cache entry without a gathered value gives the empty tag of the engine.
			if (Blueprint == Empty && Empty) Manager.AddOrUpdateBlueprintSearchMetadata(Empty, EAddOrUpdateBlueprintSearchMetadataFlags::ClearCachedValue);
			Save(Asset);
		}
		UPackage* LinkPackage = Link->GetPackage();
		Link->ClearFlags(RF_Public | RF_Standalone);
		Link->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional | REN_DoNotDirty);
		UObjectRedirector* Redirector = NewObject<UObjectRedirector>(LinkPackage, TEXT("Link"), RF_Public | RF_Standalone);
		Redirector->DestinationObject = World;
		Save(Redirector);
		World->DestroyWorld(false);
		UPackageTools::FUnloadPackageParams Unload(Packages);
		Unload.bUnloadDirtyPackages = true;
		Unload.bResetTransBuffer = true; // This test runs only in the supervisor-owned disposable editor.
		if (!TestTrue(TEXT("The fixtures are saved"), bSaved) || !TestTrue(TEXT("The fixtures unload"), UPackageTools::UnloadPackages(Unload)))
			return false;
	}
	Registry.ScanModifiedAssetFiles(Files);
	auto TestNothingLoaded = [&](const TCHAR* When)
	{
		for (const FString& Name : PackageNames)
			TestNull(*FString::Printf(TEXT("%s, %s is not loaded"), When, *Name), FindObject<UPackage>(nullptr, *Name));
	};
	TestNothingLoaded(TEXT("Before the search"));

	int32 Loads = 0;
	const FDelegateHandle LoadHandle = FCoreUObjectDelegates::OnAssetLoaded.AddLambda([&Loads](UObject*) { ++Loads; });
	auto Search = [&](const FString& Words, bool bLiterals, bool bCountOnly, const TCHAR* Format)
	{
		return UTurboMCPReadToolset::ReadTurboMCPNodeFind(Folder, Words, TEXT(""), TEXT("all"), bLiterals, TEXT("any"),
			TEXT("folder"), true, 40, TEXT("first"), bCountOnly, Format);
	};
	auto Parse = [this](const FString& Output)
	{
		AddInfo(Output.Left(4096));
		TSharedPtr<FJsonObject> Page;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Output), Page) || !Page.IsValid())
		{
			AddError(TEXT("The page is not one JSON document."));
			Page = MakeShared<FJsonObject>();
		}
		return Page.ToSharedRef();
	};
	const TSharedRef<FJsonObject> Hit = Parse(Search(TEXT("SavedIndexProbe"), false, false, TEXT("json")));
	const TSharedRef<FJsonObject> Miss = Parse(Search(TEXT("NoSuchSavedIndexTerm"), false, false, TEXT("json")));
	const TSharedRef<FJsonObject> Count = Parse(Search(TEXT("SavedIndexProbe"), false, true, TEXT("json")));
	const FString Text = Search(TEXT("SavedIndexProbe"), false, false, TEXT("text"));
	AddInfo(Text);
	FCoreUObjectDelegates::OnAssetLoaded.Remove(LoadHandle);
	TestEqual(TEXT("The search loads no asset"), Loads, 0);
	TestNothingLoaded(TEXT("After the search"));

	auto Rows = [](const TSharedRef<FJsonObject>& Page, const TCHAR* Field)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		return Page->TryGetArrayField(Field, Values) ? *Values : TArray<TSharedPtr<FJsonValue>>();
	};
	for (const TSharedRef<FJsonObject>& Page : {Hit, Miss, Count})
	{
		double Matches = -1.0;
		bool bFinished = false, bComplete = true;
		Page->TryGetNumberField(TEXT("matches_so_far"), Matches);
		Page->TryGetBoolField(TEXT("scan_finished"), bFinished);
		Page->TryGetBoolField(TEXT("complete"), bComplete);
		TestEqual(TEXT("A candidate is not a match"), Matches, 0.0);
		TestTrue(TEXT("The scan finishes"), bFinished);
		TestFalse(TEXT("The scan stays incomplete"), bComplete);
		TestEqual(TEXT("No hit row"), Rows(Page, TEXT("hits")).Num(), 0);
		TestEqual(TEXT("Each Blueprint stays skipped"), Rows(Page, TEXT("skipped")).Num(), 3);
		const TArray<TSharedPtr<FJsonValue>> Gaps = Rows(Page, TEXT("saved_index_gaps"));
		if (TestEqual(TEXT("Two gaps"), Gaps.Num(), 2))
		{
			TestEqual(TEXT("The string table Blueprint is a gap"), Gaps[0]->AsObject()->GetStringField(TEXT("asset")), ObjectPath(GapName));
			TestEqual(TEXT("The gap names the text type"), Gaps[0]->AsObject()->GetStringField(TEXT("reason")), FString(TEXT("text type: string table entry")));
			TestEqual(TEXT("The Blueprint with an empty tag is a gap"), Gaps[1]->AsObject()->GetStringField(TEXT("asset")), ObjectPath(EmptyName));
			TestEqual(TEXT("The gap names the empty tag"), Gaps[1]->AsObject()->GetStringField(TEXT("reason")), FString(TEXT("empty saved search tag")));
		}
	}
	TestEqual(TEXT("No candidate without a match"), Rows(Miss, TEXT("saved_index_candidates")).Num(), 0);
	const TArray<TSharedPtr<FJsonValue>> Candidates = Rows(Hit, TEXT("saved_index_candidates"));
	if (TestEqual(TEXT("One candidate"), Candidates.Num(), 1))
	{
		const TSharedPtr<FJsonObject> Row = Candidates[0]->AsObject();
		TestEqual(TEXT("The candidate is the readable Blueprint"), Row->GetStringField(TEXT("asset")), ObjectPath(CandidateName));
		TestEqual(TEXT("The candidate counts its nodes"), Row->GetNumberField(TEXT("matched_nodes")), 1.0);
		TestNotEqual(TEXT("The candidate has the file time"), Row->GetStringField(TEXT("package_file_time")), FString(TEXT("unknown")));
		const TArray<TSharedPtr<FJsonValue>>& Nodes = Row->GetArrayField(TEXT("nodes"));
		if (TestEqual(TEXT("The candidate lists its node"), Nodes.Num(), 1))
			TestEqual(TEXT("The node row has the GUID"), Nodes[0]->AsObject()->GetStringField(TEXT("node_guid")).Len(), 32);
	}
	const TArray<TSharedPtr<FJsonValue>> Counted = Rows(Count, TEXT("saved_index_candidates"));
	if (TestEqual(TEXT("CountOnly keeps the candidate"), Counted.Num(), 1))
		TestEqual(TEXT("CountOnly omits the node rows"), Counted[0]->AsObject()->GetArrayField(TEXT("nodes")).Num(), 0);
	TestTrue(TEXT("The text form has the candidate"), Text.Contains(TEXT("saved index candidate: ") + ObjectPath(CandidateName)));
	TestTrue(TEXT("The text form has the gap"), Text.Contains(TEXT("saved index gap: ") + ObjectPath(GapName)));
	TestTrue(TEXT("The text form keeps the count"), Text.Contains(TEXT("matches_so_far=0")) && Text.Contains(TEXT("complete=false")));
	return !HasAnyErrors();
}
#endif
