// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#include "TurboMCPTypeParser.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPNameLength.h"

#include "BlueprintEditorLibrary.h"
#include "EdGraphSchema_K2.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "UObject/Class.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"
#include "Internationalization/Regex.h"
#include "Kismet2/CompilerResultsLog.h"
#include "KismetCompilerMisc.h"
#include "Misc/OutputDevice.h"
#include "Serialization/ArchiveUObject.h"

namespace
{
	const TCHAR* const RealPattern = TEXT("^[+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][+-]?[0-9]+)?[fF]?$");

	struct FDefaultImportMessages : FOutputDevice
	{
		FString Text;
		void Serialize(const TCHAR* Message, ELogVerbosity::Type, const FName&) override
		{
			if (!Text.IsEmpty()) Text += TEXT("; ");
			Text += Message;
		}
	};

	/** Refuses text that the numeric importer accepts by accident, for example the name of an unrelated enum. */
	FString CheckNumericText(const FNumericProperty* Numeric, const FString& Default)
	{
		// Integer import accepts globally registered enum names. Numeric variables
		// require numeric text so an unrelated enum cannot silently choose their value.
		if (!CastField<FByteProperty>(Numeric) || !CastField<FByteProperty>(Numeric)->Enum)
		{
			const FString Pattern = Numeric->IsInteger()
				? TEXT("^[+-]?(?:[0-9]+|0[xX][0-9a-fA-F]+)$")
				: RealPattern;
			FRegexMatcher Matcher(FRegexPattern(Pattern), Default);
			if (!Matcher.FindNext()) return TEXT("provide a numeric literal for this numeric variable, not an enum name or malformed number.");
			if (Numeric->IsInteger())
			{
				int32 Index = (Default[0] == TEXT('+') || Default[0] == TEXT('-')) ? 1 : 0;
				const bool Negative = Default[0] == TEXT('-');
				const bool Hex = Default.Mid(Index).StartsWith(TEXT("0x"), ESearchCase::IgnoreCase);
				if (Hex) Index += 2;
				const uint64 Base = Hex ? 16 : 10;
				uint64 Magnitude = 0;
				for (; Index < Default.Len(); ++Index)
				{
					const TCHAR C = FChar::ToLower(Default[Index]);
					const uint64 Digit = C >= TEXT('a') ? C - TEXT('a') + 10 : C - TEXT('0');
					if (Magnitude > (MAX_uint64 - Digit) / Base)
						return TEXT("integer default exceeds the supported numeric range.");
					Magnitude = Magnitude * Base + Digit;
				}
				if (Negative)
				{
					if (Magnitude > static_cast<uint64>(MAX_int64) + 1)
						return TEXT("integer default exceeds the supported numeric range.");
					const int64 Signed = Magnitude == static_cast<uint64>(MAX_int64) + 1 ? MIN_int64 : -static_cast<int64>(Magnitude);
					if (!Numeric->CanHoldValue(Signed)) return TEXT("integer default is outside the declared type's range.");
				}
				else if (!Numeric->CanHoldValue(Magnitude)) return TEXT("integer default is outside the declared type's range.");
			}
		}
		return FString();
	}

	FString Trim(const FString& In) { return In.TrimStartAndEnd(); }

	void SplitTypeArguments(const FString& In, TArray<FString>& Out)
	{
		Out.Reset(); int32 Depth = 0; int32 Start = 0;
		for (int32 Index = 0; Index < In.Len(); ++Index)
		{
			if (In[Index] == TEXT('<')) { ++Depth; }
			else if (In[Index] == TEXT('>')) { --Depth; }
			else if (In[Index] == TEXT(',') && Depth == 0) { Out.Add(In.Mid(Start, Index - Start)); Start = Index + 1; }
		}
		Out.Add(In.Mid(Start));
	}

	const TMap<FString, FName>& BasicTypes()
	{
		static const TMap<FString, FName> Types = {
			{ TEXT("bool"), UEdGraphSchema_K2::PC_Boolean }, { TEXT("byte"), UEdGraphSchema_K2::PC_Byte },
			{ TEXT("int"), UEdGraphSchema_K2::PC_Int }, { TEXT("int64"), UEdGraphSchema_K2::PC_Int64 },
			{ TEXT("float"), UEdGraphSchema_K2::PC_Real }, { TEXT("real"), UEdGraphSchema_K2::PC_Real },
			{ TEXT("double"), UEdGraphSchema_K2::PC_Real }, { TEXT("name"), UEdGraphSchema_K2::PC_Name },
			{ TEXT("string"), UEdGraphSchema_K2::PC_String }, { TEXT("text"), UEdGraphSchema_K2::PC_Text }};
		return Types;
	}
	const TMap<FString, FString>& StructTypes()
	{
		static const TMap<FString, FString> Types = {
			{ TEXT("vector"), TEXT("/Script/CoreUObject.Vector") }, { TEXT("rotator"), TEXT("/Script/CoreUObject.Rotator") },
			{ TEXT("transform"), TEXT("/Script/CoreUObject.Transform") }, { TEXT("vector2d"), TEXT("/Script/CoreUObject.Vector2D") },
			{ TEXT("linearcolor"), TEXT("/Script/CoreUObject.LinearColor") }, { TEXT("color"), TEXT("/Script/CoreUObject.Color") },
			{ TEXT("timerhandle"), TEXT("/Script/Engine.TimerHandle") }};
		return Types;
	}

	bool ResolveClass(const FString& InName, UClass*& OutClass, FString& OutWhy)
	{
		OutClass = LoadObject<UClass>(nullptr, *InName);
		if (OutClass == nullptr)
		{
			OutWhy = FString::Printf(TEXT("'%s' is not a known class. Pass a loadable class object path, for example /Script/Engine.Actor."), *InName);
			return false;
		}
		if (!UEdGraphSchema_K2::IsAllowableBlueprintVariableType(OutClass))
		{
			OutWhy = FString::Printf(TEXT("class '%s' is not an allowable Blueprint variable/signature type"), *OutClass->GetPathName());
			OutClass = nullptr;
			return false;
		}
		return true;
	}

	bool ResolveStruct(UScriptStruct* Struct, FEdGraphPinType& Out, FString& OutWhy)
	{
		// The stock helper returns int on refusal. Never report that fallback as
		// a successful resolution of the requested struct.
		const FEdGraphPinType Resolved = UBlueprintEditorLibrary::GetStructType(Struct);
		if (Resolved.PinCategory != UEdGraphSchema_K2::PC_Struct
			|| Resolved.PinSubCategoryObject.Get() != Struct)
		{
			OutWhy = FString::Printf(TEXT("struct '%s' is not an allowable Blueprint variable/signature type; no substitute type was selected"), *Struct->GetPathName());
			return false;
		}
		Out = Resolved;
		return true;
	}

	bool ResolveBare(const FString& InText, FEdGraphPinType& Out, FString& OutWhy)
	{
		const FString Lower = InText.ToLower();
		if (const FName* Basic = BasicTypes().Find(Lower))
		{
			Out = UBlueprintEditorLibrary::GetBasicTypeByName(*Basic);
			if (Lower == TEXT("float")) Out.PinSubCategory = UEdGraphSchema_K2::PC_Float;
			return true;
		}
		if (const FString* StructPath = StructTypes().Find(Lower))
		{
			if (UScriptStruct* Struct = FindObject<UScriptStruct>(nullptr, **StructPath)) { return ResolveStruct(Struct, Out, OutWhy); }
			OutWhy = FString::Printf(TEXT("the engine struct '%s' could not be found"), **StructPath); return false;
		}
		UObject* Object = LoadObject<UObject>(nullptr, *InText);
		if (UClass* Class = Cast<UClass>(Object))
		{
			if (!ResolveClass(InText, Class, OutWhy)) return false;
			Out.PinCategory = Class->HasAnyClassFlags(CLASS_Interface)
				? UEdGraphSchema_K2::PC_Interface : UEdGraphSchema_K2::PC_Object;
			Out.PinSubCategoryObject = Class;
			return true;
		}
		if (UScriptStruct* Struct = Cast<UScriptStruct>(Object)) { return ResolveStruct(Struct, Out, OutWhy); }
		if (UEnum* Enum = Cast<UEnum>(Object))
		{
			if (!UEdGraphSchema_K2::IsAllowableBlueprintVariableType(Enum))
			{
				OutWhy = FString::Printf(TEXT("enum '%s' is not an allowable Blueprint variable/signature type"), *Enum->GetPathName());
				return false;
			}
			Out.PinCategory = UEdGraphSchema_K2::PC_Byte;
			Out.PinSubCategoryObject = Enum;
			return true;
		}
		OutWhy = Object == nullptr
			? FString::Printf(TEXT("'%s' is not a recognized type or a loadable class, struct or enum object path. For structs, pass the plain object path, for example /Script/CoreUObject.Vector or /Game/Types/ST_Item.ST_Item, without a struct: prefix"), *InText)
			: FString::Printf(TEXT("%s is a %s, and is not a class, struct or enum"), *InText, *Object->GetClass()->GetName());
		return false;
	}
}

bool FTurboMCPTypeParser::BracketsBalance(const FString& In, FString& OutWhy)
{
	int32 Depth = 0;
	for (const TCHAR Character : In)
	{
		if (Character == TEXT('<')) { ++Depth; }
		else if (Character == TEXT('>') && --Depth < 0)
		{
			OutWhy = TEXT("a '>' closes before any '<' opens");
			return false;
		}
	}
	if (Depth != 0) { OutWhy = FString::Printf(TEXT("%d '<' is never closed"), Depth); return false; }
	return true;
}

void FTurboMCPTypeParser::SplitTopLevel(const FString& In, TCHAR InSeparator, TArray<FString>& Out)
{
	Out.Reset();
	int32 Depth = 0;
	int32 Start = 0;
	for (int32 Index = 0; Index < In.Len(); ++Index)
	{
		const TCHAR Character = In[Index];
		if (Character == TEXT('<') || Character == TEXT('(')
			|| Character == TEXT('[') || Character == TEXT('{'))
		{
			++Depth;
		}
		else if (Character == TEXT('>') || Character == TEXT(')')
			|| Character == TEXT(']') || Character == TEXT('}'))
		{
			--Depth;
		}
		else if (Character == InSeparator && Depth == 0)
		{
			Out.Add(In.Mid(Start, Index - Start));
			Start = Index + 1;
		}
	}
	Out.Add(In.Mid(Start));
}

bool FTurboMCPTypeParser::Resolve(const FString& InType, FEdGraphPinType& OutPinType, FString& OutWhy)
{
	OutPinType = FEdGraphPinType();
	OutWhy.Empty();
	const FString Text = Trim(InType);
	if (Text.IsEmpty()) { OutWhy = TEXT("no type given"); return false; }
	if (!TurboMCPNameLength::Fits(Text)) { OutWhy = TEXT("the type text is too long: ") + TurboMCPNameLength::Limit(); return false; }
	if (!BracketsBalance(Text, OutWhy)) { OutWhy = FString::Printf(TEXT("the type '%s' is not balanced: %s"), *Text, *OutWhy); return false; }

	const FString Lower = Text.ToLower();
	struct FContainer { const TCHAR* Prefix; EPinContainerType Kind; };
	static const FContainer Containers[] = { { TEXT("array<"), EPinContainerType::Array }, { TEXT("set<"), EPinContainerType::Set }, { TEXT("map<"), EPinContainerType::Map } };
	for (const FContainer& Container : Containers)
	{
		const FString Prefix(Container.Prefix);
		if (!Lower.StartsWith(Prefix)) { continue; }
		if (!Text.EndsWith(TEXT(">"))) { OutWhy = FString::Printf(TEXT("the type '%s' does not end with '>'"), *Text); return false; }
		const FString Contents = Text.Mid(Prefix.Len(), Text.Len() - Prefix.Len() - 1);
		TArray<FString> Parts; SplitTypeArguments(Contents, Parts);
		if ((Container.Kind == EPinContainerType::Map && Parts.Num() != 2) || (Container.Kind != EPinContainerType::Map && Parts.Num() != 1))
		{ OutWhy = FString::Printf(TEXT("'%s' has the wrong number of contained types"), *Text); return false; }
		FEdGraphPinType Key; if (!Resolve(Trim(Parts[0]), Key, OutWhy)) { return false; }
        // Stock helper failures return scalar int, not an error. Refuse first
        // rather than silently authoring a different variable/function signature.
        if (Key.IsContainer())
        { OutWhy = TEXT("nested containers are not supported; wrap the inner container in a struct"); return false; }
        if (Container.Kind != EPinContainerType::Array && !FBlueprintEditorUtils::HasGetTypeHash(Key))
        { OutWhy = TEXT("set elements and map keys require a hashable type"); return false; }
		if (Container.Kind == EPinContainerType::Array) { OutPinType = UBlueprintEditorLibrary::GetArrayType(Key); return true; }
		if (Container.Kind == EPinContainerType::Set) { OutPinType = UBlueprintEditorLibrary::GetSetType(Key); return true; }
		FEdGraphPinType Value; if (!Resolve(Trim(Parts[1]), Value, OutWhy)) { return false; }
		if (Value.IsContainer()) { OutWhy = TEXT("map values cannot be containers; wrap the value in a struct"); return false; }
		OutPinType = UBlueprintEditorLibrary::GetMapType(Key, Value); return true;
	}

	struct FReference { const TCHAR* Prefix; const FName Category; };
	static const FReference References[] = { { TEXT("interface<"), UEdGraphSchema_K2::PC_Interface }, { TEXT("object<"), UEdGraphSchema_K2::PC_Object }, { TEXT("class<"), UEdGraphSchema_K2::PC_Class }, { TEXT("softobject<"), UEdGraphSchema_K2::PC_SoftObject }, { TEXT("softclass<"), UEdGraphSchema_K2::PC_SoftClass } };
	for (const FReference& Reference : References)
	{
		const FString Prefix(Reference.Prefix);
		if (!Lower.StartsWith(Prefix)) { continue; }
		if (!Text.EndsWith(TEXT(">"))) { OutWhy = FString::Printf(TEXT("the typed reference '%s' does not end with '>'"), *Text); return false; }
		const FString ClassName = Trim(Text.Mid(Prefix.Len(), Text.Len() - Prefix.Len() - 1));
		if (ClassName.IsEmpty()) { OutWhy = FString::Printf(TEXT("'%s' names no class"), *Text); return false; }
		UClass* Class = nullptr; if (!ResolveClass(ClassName, Class, OutWhy)) { return false; }
		const bool bInterface = Class->HasAnyClassFlags(CLASS_Interface);
		if (Reference.Category == UEdGraphSchema_K2::PC_Interface && !bInterface)
		{ OutWhy = FString::Printf(TEXT("'%s' is not an interface class"), *ClassName); return false; }
		if (bInterface && Reference.Category != UEdGraphSchema_K2::PC_Interface)
		{ OutWhy = FString::Printf(TEXT("'%s' is an interface; use interface<%s>"), *ClassName, *ClassName); return false; }
		OutPinType.PinCategory = Reference.Category;
		OutPinType.PinSubCategoryObject = Class;
		return true;
	}
	return ResolveBare(Text, OutPinType, OutWhy);
}

FString FTurboMCPTypeParser::NormalizeDefault(const FEdGraphPinType& Type, FString& InOutDefault)
{
	if (InOutDefault.IsEmpty()) return FString();
	if (!Type.IsContainer() && Type.PinCategory == UEdGraphSchema_K2::PC_String) return FString();
	if (!Type.IsContainer() && Type.PinCategory == UEdGraphSchema_K2::PC_Name)
		return TurboMCPNameLength::Fits(InOutDefault) ? FString() : TurboMCPNameLength::Limit() + TEXT(".");

	if (!Type.IsContainer() && !TurboMCPNameLength::FitsPin(Type, InOutDefault)) return TurboMCPNameLength::Limit() + TEXT(".");

	// An unlinked property in transient storage. The check changes no Blueprint, struct or generated class.
	UScriptStruct* Scope = NewObject<UScriptStruct>(GetTransientPackage());
	FCompilerResultsLog Messages;
	TUniquePtr<FProperty> Property(FKismetCompilerUtilities::CreatePropertyOnScope(
		Scope, TEXT("Value"), Type, nullptr, CPF_None, GetDefault<UEdGraphSchema_K2>(), Messages));
	if (!Property || Messages.NumErrors > 0)
		return TEXT("the declared type could not be represented as a variable property.");
	FArchiveUObject Archive;
	Property->LinkWithoutChangingOffset(Archive);
	const FString LongText = TurboMCPDataAssetValues::LongTextIssue(Property.Get(), InOutDefault, nullptr);
	if (!LongText.IsEmpty()) return LongText;
	const FNumericProperty* Numeric = CastField<FNumericProperty>(Property.Get());
	if (Numeric)
	{
		const FString NumericError = CheckNumericText(Numeric, InOutDefault);
		if (!NumericError.IsEmpty()) return NumericError;
	}

	// Two readers exist. ImportText reads the property text that the engine exports, for example (X=100).
	// The compiler uses PropertyValueFromString_Direct, which has another form for Vector, Rotator, Transform and
	// LinearColor, and reads a leading zero as octal. On a failure it keeps the type default without an error.
	FDefaultConstructedPropertyElement Compiled(Property.Get());
	const bool bCompilerReads = FBlueprintEditorUtils::PropertyValueFromString_Direct(
		Property.Get(), InOutDefault, static_cast<uint8*>(Compiled.GetObjAddress()), nullptr, PPF_None);
	const FStructProperty* Struct = CastField<FStructProperty>(Property.Get());
	const bool bMathStruct = Struct && (Struct->Struct == TBaseStructure<FVector>::Get() || Struct->Struct == TBaseStructure<FRotator>::Get()
		|| Struct->Struct == TBaseStructure<FTransform>::Get() || Struct->Struct == TBaseStructure<FLinearColor>::Get());
	if (bMathStruct)
	{
		// The importer and the compiler read a member such as X=abc or X= as zero and give no message.
		// A member ends at a comma, a bracket, the | of a Transform, or a space before the next member.
		const FRegexPattern Real(RealPattern);
		FRegexMatcher Members(FRegexPattern(TEXT("=\\s*([^\\s(),=|](?:(?!\\s+[A-Za-z0-9]+\\s*=)[^(),=|])*|(?=[,)|]|$))")), InOutDefault);
		while (Members.FindNext())
			if (!FRegexMatcher(Real, Members.GetCaptureGroup(1).TrimEnd()).FindNext())
				return FString::Printf(TEXT("'%s' is not a number."), *Members.GetCaptureGroup(1));
		if (bCompilerReads) return FString();
	}

	FDefaultConstructedPropertyElement Imported(Property.Get());
	FString ImportError;
	if (Struct || Type.IsContainer())
	{
		// The engine importer skips an unknown or a bad member and gives no message.
		TurboMCPDataAssetValues::ImportValue(Property.Get(), InOutDefault, Imported.GetObjAddress(), nullptr, ImportError);
	}
	else
	{
		FDefaultImportMessages ImportMessages;
		const TCHAR* End = Property->ImportText_Direct(*InOutDefault, Imported.GetObjAddress(), nullptr, PPF_None, &ImportMessages);
		if (!End || !FString(End).TrimStartAndEnd().IsEmpty() || !ImportMessages.Text.IsEmpty())
			ImportError = TEXT("provide complete Unreal property text with no trailing characters. ") + ImportMessages.Text;
	}
	if (!ImportError.IsEmpty()) return ImportError;
	if (Numeric && Numeric->IsFloatingPoint() && !FMath::IsFinite(Numeric->GetFloatingPointPropertyValue(Imported.GetObjAddress())))
		return TEXT("floating-point default must be finite and fit the declared type.");
	// The importer stores None for an object that it cannot find, and it reports no message.
	if (const FObjectProperty* Object = CastField<FObjectProperty>(Property.Get());
		Object && !Object->GetObjectPropertyValue(Imported.GetObjAddress())
		&& InOutDefault != TEXT("None") && InOutDefault != TEXT("()"))
		return TEXT("the referenced object was not found, or it does not have the declared class.");
	// Text values carry localization keys that each import creates again, so equal texts do not compare equal.
	if (bCompilerReads && (CastField<FTextProperty>(Property.Get()) || Property->Identical(Compiled.GetObjAddress(), Imported.GetObjAddress())))
		return FString();

	// The compiler text of a Transform has the rotation in degrees, so a rotated quaternion never reads back exactly.
	auto SameValue = [&Property, Struct](const void* A, const void* B)
	{
		if (!Struct || Struct->Struct != TBaseStructure<FTransform>::Get()) return Property->Identical(A, B);
		const FTransform& Left = *static_cast<const FTransform*>(A);
		const FTransform& Right = *static_cast<const FTransform*>(B);
		return Left.GetTranslation() == Right.GetTranslation() && Left.GetScale3D() == Right.GetScale3D()
			&& Left.GetRotation().Equals(Right.GetRotation());
	};
	FString Canonical;
	FDefaultConstructedPropertyElement ReadBack(Property.Get());
	if (!FBlueprintEditorUtils::PropertyValueToString_Direct(Property.Get(), static_cast<const uint8*>(Imported.GetObjAddress()), Canonical, nullptr)
		|| !FBlueprintEditorUtils::PropertyValueFromString_Direct(Property.Get(), Canonical, static_cast<uint8*>(ReadBack.GetObjAddress()), nullptr, PPF_None)
		|| !SameValue(ReadBack.GetObjAddress(), Imported.GetObjAddress()))
		return FString::Printf(TEXT("the Blueprint compiler cannot read this value exactly; the nearest text that it reads is '%s'."), *Canonical);
	InOutDefault = MoveTemp(Canonical);
	return FString();
}
