# Sourced by the scripts that build ChiaKeyCore with plain clang++.
# Expects SOURCE_DIR. Keep in sync with Scripts/test-ios-core-syntax.sh.
HEADER_SHIMS="$SOURCE_DIR/Frameworks/HeaderShims"
CORE_DEFINES=(
  -DOV_USE_SQLITE
  -DOVIMMANDARIN_IDENTIFIER='"Mandarin"'
  -DOVIMMANDARIN_PUNCTUATIONS_TABLE_PREFIX='"Punctuations"'
  -DOVIMSMARTMANDARIN_IDENTIFIER='"SmartMandarin"'
  -DOVIMTRADITIONALMANDARIN_IDENTIFIER='"TraditionalMandarin"'
  -DOVIMTRADITIONALMANDARIN_USE_ABSOLUTE_ORDER_QUERY_STRING=1
  -DOVAFASSOCIATEDPHRASE_IDENTIFIER='"AssociatedPhrase"'
  -DOVIMGENERIC_IDENTIFIER_PREFIX='"Generic"'
)
CORE_SOURCES=(
  "$SOURCE_DIR/Frameworks/ChiaKeyCore/Source/ChiaKeyCore.cpp"
  "$SOURCE_DIR/Frameworks/ChiaKeyCore/Source/ChiaKeyCoreC.cpp"
  "$SOURCE_DIR/Frameworks/ChiaKeyCore/Source/UserPhraseStore.cpp"
  "$SOURCE_DIR/Frameworks/ChiaKeyCore/Source/LexiconPackageManifest.cpp"
  "$SOURCE_DIR/Frameworks/ChiaKeyCore/Source/LexiconPackageSignature.cpp"
  "$SOURCE_DIR/Frameworks/ChiaKeyCore/Source/LexiconPackageStore.cpp"
  "$SOURCE_DIR/Frameworks/ChiaKeyCore/Source/LexiconProbes.cpp"
  "$SOURCE_DIR/Frameworks/OpenVanilla/Source/OVFrameworkInfo.cpp"
  "$SOURCE_DIR/Frameworks/PlainVanilla/Source/PVPropertyListExpat.cpp"
  "$SOURCE_DIR/Frameworks/Formosa/Source/Mandarin.cpp"
  "$SOURCE_DIR/Frameworks/Manjusri/Source/Node.cpp"
  "$SOURCE_DIR/ModulePackages/OVIMMandarin/OVIMSmartMandarin.cpp"
  "$SOURCE_DIR/ModulePackages/OVIMMandarin/OVIMTraditionalMandarin.cpp"
  "$SOURCE_DIR/ModulePackages/OVIMMandarin/OVAFAssociatedPhrase.cpp"
  "$SOURCE_DIR/ModulePackages/OVIMGeneric/OVIMGeneric.cpp"
  "$SOURCE_DIR/ModulePackages/OVIMGeneric/OVIMGenericPackage.cpp"
)

CORE_INCLUDES=(
  -I"$HEADER_SHIMS"
  -I"$SOURCE_DIR/Frameworks/OpenVanilla/Headers"
  -I"$SOURCE_DIR/Frameworks/PlainVanilla/Headers"
  -I"$SOURCE_DIR/Frameworks/Formosa/Headers"
  -I"$SOURCE_DIR/Frameworks/Manjusri/Headers"
  -I"$SOURCE_DIR/Frameworks/ChiaKeyCore/Headers"
  -I"$SOURCE_DIR/ModulePackages/OVIMMandarin"
  -I"$SOURCE_DIR/ModulePackages/OVIMGeneric"
)
CORE_LIBRARIES=(-lsqlite3 -lexpat -framework Security -framework CoreFoundation)
