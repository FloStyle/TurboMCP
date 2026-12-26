// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#include "TurboMCPPinLiteral.h"

#include "KismetCompilerMisc.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Serialization/ArchiveUObject.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPNameLength.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

FString TurboMCPPinLiteral::LiteralIssue(const UEdGraphPin& Pin, const FString& Literal)
{
	const FEdGraphPinType& Type = Pin.PinType;
	if (!TurboMCPNameLength::FitsPin(Type, Literal)) return TurboMCPNameLength::Limit();
	const bool bContainer = Type.IsContainer();
	if (Literal.IsEmpty() || (!bContainer && Type.PinCategory == UEdGraphSchema_K2::PC_String)) return FString();

	const UObject* Struct = Type.PinSubCategoryObject.Get();
	const bool bUncheckedStruct = !bContainer && Type.PinCategory == UEdGraphSchema_K2::PC_Struct && Struct != nullptr
		&& Struct != TBaseStructure<FVector>::Get() && Struct != TVariantStructure<FVector3f>::Get() && Struct != TBaseStructure<FRotator>::Get()
		&& Struct != TBaseStructure<FTransform>::Get() && Struct != TBaseStructure<FLinearColor>::Get();
	if (!bUncheckedStruct && TurboMCPNameLength::Fits(Literal)) return FString();
	// The text that the pin has already stays legal, so that a complete graph document can keep each unchanged pin.
	if (Type.PinCategory != UEdGraphSchema_K2::PC_Text && Pin.DefaultValue.Equals(Literal, ESearchCase::CaseSensitive)) return FString();

	// An unlinked property in transient storage. The check changes no pin and no Blueprint.
	FCompilerResultsLog Messages;
	const TUniquePtr<FProperty> Property(FKismetCompilerUtilities::CreatePropertyOnScope(NewObject<UScriptStruct>(GetTransientPackage()),
		TEXT("Value"), Type, nullptr, CPF_None, GetDefault<UEdGraphSchema_K2>(), Messages));
	if (!Property || Messages.NumErrors > 0) return TurboMCPNameLength::Fits(Literal) ? FString() : TurboMCPNameLength::Limit();
	FArchiveUObject Archive;
	Property->LinkWithoutChangingOffset(Archive);
	if (!bUncheckedStruct) return TurboMCPDataAssetValues::LongTextIssue(Property.Get(), Literal, nullptr);

	FString Error;
	TurboMCPDataAssetValues::FValue Scratch(Property.Get());
	// The compiler uses the same flag. It keeps a gameplay tag that the project does not declare.
	TurboMCPDataAssetValues::ImportValue(Property.Get(), Literal, Scratch.Get(), nullptr, Error, PPF_SerializedAsImportText);
	return Error;
}
