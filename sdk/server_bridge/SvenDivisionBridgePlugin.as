// ============================================================================
// SvenDivisionBridgePlugin.as — Drop-in Zero-Asset Server Plugin Example
// ============================================================================
// Put this file + SvenDivisionBridge.as in:
//   svencoop_addon/scripts/plugins/SvenDivisionBridge/
// And add to svencoop/default_plugins.txt:
//   "plugin"
//   {
//       "name"   "SvenDivisionBridge"
//       "script" "SvenDivisionBridge/SvenDivisionBridgePlugin"
//   }
//
// Zero sprites, zero downloads, zero impact on players without SvenDivision!
// ============================================================================

#include "SvenDivisionBridge"

void PluginInit()
{
	g_Module.ScriptInfo.SetAuthor("ProjectSvenDivision");
	g_Module.ScriptInfo.SetContactInfo("Open Bridge SDK");

	// Change "MyServer" to your server's display name (shown in client's green bridge banner)
	SdivBridge::Init("MyServer", "mobhp,dmg");

	// Optional plug-and-play 3D features (pure protocol, no server sprites needed!)
	SdivBridge::EnableAutoWorldDmg(true); // 3D floating damage numbers (headshot/crit/kill/ally)
	SdivBridge::EnableAutoMobHp(true);    // 144Hz client-interpolated 3D monster overhead HP bars
}
