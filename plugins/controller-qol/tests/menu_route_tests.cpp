#include "menu_route_profile.h"
#include "policy.h"
#include <cstdio>
#include <cstdlib>
void Check(bool ok,const char* text) {if(!ok){std::fprintf(stderr,"FAIL: %s\n",text);std::exit(1);}}
void CheckModInformationRoutes(unsigned panels) {
    for(bool registered : {false,true}) {
        int routeCalls=0,nativeCalls=0,backgroundCycles=0;
        for(unsigned action : {7u,8u,19u,20u}) {
            const int mapped=Probe::MenuAction(true,action,(panels&Probe::ModInformationPanelBit)!=0);
            if(mapped>=0) {
                ++routeCalls;
                if(!registered) ++nativeCalls;
                if(mapped==19 || mapped==20) ++backgroundCycles;
            }
        }
        Check(routeCalls==0 && nativeCalls==0 && backgroundCycles==0,
              "Mod Information owns navigation before either background route");
    }
}
int main() {
    Check(!Probe::GroundLootHooksRequired(false,false),"ground hooks remain off when both loot features are disabled");
    Check(Probe::GroundLootHooksRequired(true,false),"direct ground pickup enables ground hooks");
    Check(Probe::GroundLootHooksRequired(false,true),"filtered A-button blocking independently enables ground hooks");
    Check(!Probe::BlockNativePickup(false,true,false,false),"disabled pickup policies do not block native pickup");
    Check(!Probe::BlockNativePickup(false,true,true,true),"visible filtered-policy item remains pickable");
    Check(Probe::BlockNativePickup(false,false,true,false),"hidden item is blocked without enabling shortcuts");
    Check(!Probe::BlockNativePickup(false,true,true,true),"modifier alone cannot activate a disabled shortcut");
    Check(Probe::BlockNativePickup(true,true,false,true),"enabled shortcut suppresses native pickup while held");
    Check(Probe::BatchFeatureEnabled(true,true),"enabled batch feature follows enabled master");
    Check(!Probe::BatchFeatureEnabled(true,false),"feature gate disables batch action");
    Check(!Probe::BatchFeatureEnabled(false,true),"master gate disables batch action");
    Check(Probe::GroundShortcutsEnabled(true,true),"enabled direct ground pickup permits shortcuts");
    Check(!Probe::GroundShortcutsEnabled(true,false),"filtered A-only mode does not permit shortcuts");
    Check(!Probe::GroundShortcutsEnabled(false,true),"disabled plugin does not permit shortcuts");
    Check(Probe::LootFilterTab("ItemListTabs","LootFilterRuleDetailsPanel",true),"exact rule editor tab");
    Check(!Probe::LootFilterTab("OtherTabs","LootFilterRuleDetailsPanel",true) && !Probe::LootFilterTab("ItemListTabs","OtherPanel",true) && !Probe::LootFilterTab("ItemListTabs","LootFilterRuleDetailsPanel",false),"unrelated and hidden tabs excluded");
    for(unsigned mask : {16U,32U,64U}) Check(!Probe::GroundShortcutsAllowed(0,mask),"loot editor excludes world shortcuts");

    Check(Probe::GroundShortcutsAllowed(0,0),"world loot allowed outside menus");
    Check(Probe::WorldGroundInput(true,true,0,0,0),"live HUD owns ground chords");
    Check(!Probe::WorldGroundInput(false,true,0,0,0) && !Probe::WorldGroundInput(true,false,0,0,0),"unknown/left session fails open");
    for(const auto name:{"PlayerInventoryExpansionLayout","PlayerInventoryOriginalLayout","CharacterStatsPanel","NpcDialogPanel","HireMenuPanel"})
        Check(!Probe::WorldGroundInput(true,true,0,0,Probe::WorldBlockingPanelBit(name)),"inventory/dialog A remains native");
    Check(!Probe::WorldGroundInput(true,true,1,0,0) && !Probe::WorldGroundInput(true,true,0,4,0),"stash and settings A remain native");
    for(unsigned panel : {1U,2U,4U,8U}) Check(!Probe::GroundShortcutsAllowed(0,panel),"Quest Skills Options Chronicle bumpers cannot queue ground loot");
    Check(!Probe::GroundShortcutsAllowed(1,0),"dedicated stash panel excludes world loot");
    Check(Probe::SubPanelBit("ChroniclePanel")==8,"Chronicle lifecycle isolated");
    Check(Probe::ChronicleTab("ChronicleTabs","ChroniclePanel",true),"verified Chronicle widget admitted");
    Check(!Probe::ChronicleTab("OtherTabs","ChroniclePanel",true) && !Probe::ChronicleTab("ChronicleTabs","SettingsPanel",true) && !Probe::ChronicleTab("ChronicleTabs","ChroniclePanel",false),"unrelated and hidden Chronicle widgets untouched");
    Check(Probe::SubMenuAction(true,19)==7 && Probe::SubMenuAction(true,20)==8 && Probe::SubMenuAction(true,7)==-1 && Probe::SubMenuAction(true,8)==-1,"Chronicle inner bumpers and outer triggers");
    Check(Probe::SubPanelBit("SettingsPanel")==4,"settings lifecycle classified");
    Check(Probe::OptionsTab("OptionsTabs","SettingsPanel",true),"verified settings widget admitted");
    Check(!Probe::OptionsTab("OtherTabs","SettingsPanel",true) && !Probe::OptionsTab("OptionsTabs","OtherPanel",true) && !Probe::OptionsTab("OptionsTabs","SettingsPanel",false),"unrelated and hidden widgets untouched");
    Check(Probe::SubMenuAction(true,19)==7 && Probe::SubMenuAction(true,20)==8,"Options bumpers route to inner tabs");
    Check(Probe::SubMenuAction(true,7)==-1 && Probe::SubMenuAction(true,8)==-1,"Options triggers released to outer menu");
    Check(Probe::SubMenuAction(true,0)==0 && Probe::SubMenuAction(false,19)==19,"other controls and disabled mode preserved");
    {
        bool setHold=false;
        Check(Probe::SkillTreeAction(true,0,false,false,setHold)==0 && setHold,"Skill Tree initial A press promotes hold-complete");
        Check(Probe::SkillTreeAction(true,0,true,false,setHold)==-1 && !setHold,"Skill Tree A repeat is consumed");
        Check(Probe::SkillTreeAction(true,0,false,true,setHold)==-1 && !setHold,"Skill Tree A hold-complete is consumed");
        Check(Probe::SkillTreeAction(true,0,true,true,setHold)==-1 && !setHold,"Skill Tree A repeat+hold is consumed");
        Check(Probe::SkillTreeAction(true,19,false,false,setHold)==7 && !setHold,"Skill Tree LB still translates to tab left");
        Check(Probe::SkillTreeAction(true,20,false,false,setHold)==8 && !setHold,"Skill Tree RB still translates to tab right");
        Check(Probe::SkillTreeAction(true,7,false,false,setHold)==-1 && !setHold,"Skill Tree LT still releases to outer menu");
        Check(Probe::SkillTreeAction(true,8,false,false,setHold)==-1 && !setHold,"Skill Tree RT still releases to outer menu");
        Check(Probe::SkillTreeAction(true,1,false,false,setHold)==1 && !setHold,"Skill Tree B passes through untouched");
        Check(Probe::SkillTreeAction(false,0,false,false,setHold)==0 && !setHold,"disabled Skill Tree policy leaves A native");
    }
    Check(Probe::ModInformationPanelBit==128,"Mod Information has an independent lifecycle bit");
    Check(Probe::SubPanelBit("modinfo_aa")==Probe::ModInformationPanelBit,"exact Mod Information shell classified");
    for(const auto name : {"", "modinfo_", "modinfo_aaa", "modinfo_aahd", "Modinfo_aa", "other_modinfo_aa"})
        Check(Probe::SubPanelBit(name)==0,"Mod Information shell lookalikes excluded");
    Check(Probe::ModInformationTab("OptionsTabs","modinfo_aa",true),"exact visible Mod Information tabs admitted");
    Check(!Probe::ModInformationTab("OptionsTabs","modinfo_aa",false),"hidden Mod Information tabs excluded");
    for(const auto widget : {"", "OptionsTabsExtra", "OtherTabs"})
        Check(!Probe::ModInformationTab(widget,"modinfo_aa",true),"unrelated Mod Information widgets untouched");
    for(const auto parent : {"SettingsPanel", "modinfo_generalinformation", "modinfo_aaa", "", "OtherPanel"})
        Check(!Probe::ModInformationTab("OptionsTabs",parent,true),"Mod Information tabs require the exact direct shell parent");
    Check(!Probe::OptionsTab("OptionsTabs","modinfo_aa",true),"Mod Information remains separate from stock Options");

    // Model shell and content notifications independently: switching pages must
    // never release navigation to the menu behind the information window.
    unsigned modInformationPanels=0;
    modInformationPanels|=Probe::SubPanelBit("modinfo_aa");
    CheckModInformationRoutes(modInformationPanels);
    Check(!Probe::GroundShortcutsAllowed(0,modInformationPanels) &&
          !Probe::WorldGroundInput(true,true,0,modInformationPanels,0),"Mod Information excludes world loot input");
    for(const auto page : {"modinfo_generalinformation", "modinfo_orbs", "modinfo_itemenchantments",
                           "modinfo_runetable", "modinfo_gemtable", "modinfo_sundercharms", "modinfo_tab7"}) {
        Check(Probe::SubPanelBit(page)==0,"content page does not own the shell lifecycle bit");
        modInformationPanels|=Probe::SubPanelBit(page);
        CheckModInformationRoutes(modInformationPanels);
        modInformationPanels&=~Probe::SubPanelBit(page);
        Check(modInformationPanels==Probe::ModInformationPanelBit,"content close preserves shell ownership");
        CheckModInformationRoutes(modInformationPanels);
    }
    modInformationPanels|=Probe::SubPanelBit("SettingsPanel");
    modInformationPanels&=~Probe::SubPanelBit("modinfo_aa");
    Check(modInformationPanels==Probe::SubPanelBit("SettingsPanel"),"shell close preserves another panel's ownership");
    Check(Probe::MenuAction(true,7,(modInformationPanels&Probe::ModInformationPanelBit)!=0)==19,
          "shell close restores ordinary trigger navigation");
    modInformationPanels|=Probe::SubPanelBit("modinfo_aa");
    CheckModInformationRoutes(modInformationPanels);
    modInformationPanels=0; // Model the HUD/session lifecycle reset boundary.
    Check(Probe::MenuAction(true,8,(modInformationPanels&Probe::ModInformationPanelBit)!=0)==20 &&
          Probe::WorldGroundInput(true,true,0,modInformationPanels,0),"HUD reset restores menu and world input ownership");

    for(unsigned action=0;action<256;++action) {
        const bool navigation=action==7 || action==8 || action==19 || action==20;
        Check(Probe::MenuAction(true,action,true)==(navigation?-1:static_cast<int>(action)),
              "modal route blocks only four navigation actions; A B and other actions pass through");
        const int ordinary=(action==19 || action==20)?-1:
                           action==7?19:action==8?20:static_cast<int>(action);
        Check(Probe::MenuAction(true,action,false)==ordinary,"ordinary menu mapping is unchanged for every action");
        for(bool modal : {false,true})
            Check(Probe::MenuAction(false,action,modal)==static_cast<int>(action),"disabled remapping passes every action through");
    }
    Check(Probe::RecoverControllerLabels(true,true,true,1,0),"stale display recovered");
    Check(!Probe::RecoverControllerLabels(true,true,true,1,1),"healthy display not rebuilt");
    Check(!Probe::RecoverControllerLabels(true,true,false,1,0),"menu suppression retained");
    Check(!Probe::RecoverControllerLabels(true,false,true,1,0),"keyboard mode untouched");
    Check(!Probe::RecoverControllerLabels(false,true,true,1,0),"disabled recovery untouched");
    Check(!Probe::RecoverControllerLabels(true,true,true,-1,0) && !Probe::RecoverControllerLabels(true,true,true,1,2),"unknown state refused");
    Check(Probe::LockFilteredLabels(true,true,true,true,true,0),"controller filtered labels locked");
    Check(!Probe::LockFilteredLabels(true,true,true,true,false,0),"keyboard Alt press/release pass through");
    Check(!Probe::LockFilteredLabels(true,true,true,true,true,1),"unfiltered channel untouched");
    Check(!Probe::LockFilteredLabels(true,true,true,false,true,0),"out of game native labels preserved");
    for(bool controller : {true,false,true,false})
        Check(Probe::LockFilteredLabels(true,true,true,true,controller,0)==controller,"input mode transitions update ownership");
    Check(Probe::EnterFilterItems(true,true,13),"focused filter Down enters lower section");
    Check(!Probe::EnterFilterItems(false,true,13) && !Probe::EnterFilterItems(true,false,13),"disabled or unfocused input passes through");
    for(unsigned action : {0u,7u,8u,12u,16u,19u,20u,22u})
        Check(!Probe::EnterFilterItems(true,true,action),"other actions and nested section event pass through");
    Check(Probe::RecoverFilterTabFocus(0,1,true),"Equipment to Items missing focus recovered");
    Check(Probe::RecoverFilterTabFocus(1,0,true),"Items nested rows to Equipment missing focus recovered");
    Check(!Probe::RecoverFilterTabFocus(0,0,true) && !Probe::RecoverFilterTabFocus(1,1,true) &&
          !Probe::RecoverFilterTabFocus(0,1,false) && !Probe::RecoverFilterTabFocus(1,0,false) &&
          !Probe::RecoverFilterTabFocus(~0u,1,true) && !Probe::RecoverFilterTabFocus(0,2,true),"unchanged, healthy and unknown transitions preserved");
    using namespace QolMenuRoute;
    constexpr uintptr_t game=0x140000000,core=0xc0de5000000;
    struct FakeMaho { uintptr_t importTarget; unsigned char thunk[6]; } fake{};
    fake.importTarget=core+Dispatcher;
    const auto slotAddr=reinterpret_cast<uintptr_t>(&fake.importTarget);
    const auto thunkAddr=reinterpret_cast<uintptr_t>(fake.thunk);
    fake.thunk[0]=0xff;fake.thunk[1]=0x25;
    const int32_t delta=static_cast<int32_t>(slotAddr-(thunkAddr+6));
    std::memcpy(fake.thunk+2,&delta,4);
    Check(ValidLinks(game,core,thunkAddr,game+0x27e620),"qualified route chain");
    Check(!ValidLinks(game,core,0,game+0x27e620),"null slot rejected");
    fake.importTarget=core+Dispatcher+1;
    Check(!ValidLinks(game,core,thunkAddr,game+0x27e620),"foreign dispatcher rejected");
    fake.importTarget=core+Dispatcher;
    Check(!ValidLinks(game,core,thunkAddr,game+0x27df80),"wrong forwarding ABI/path rejected");
    fake.thunk[1]^=1;
    Check(!ValidLinks(game,core,thunkAddr,game+0x27e620),"changed thunk rejected");
    // Model native versus loader-owned menu navigation. Both must receive the
    // translated trigger exactly once; bumpers must never reach either route.
    for(bool registered : {false,true}) {
        for(unsigned action : {7u,8u,19u,20u,0u,9u}) {
            int routeCalls=0,nativeCalls=0,selection=0;
            const int mapped=Probe::MenuAction(true,action);
            if(mapped>=0) {
                ++routeCalls;
                if(registered && (mapped==19 || mapped==20)) selection=mapped;
                else {++nativeCalls;selection=mapped;}
            }
            Check(routeCalls==((action==19 || action==20)?0:1),"bumpers blocked before loader route");
            if(action==7 || action==8) {
                Check(selection==static_cast<int>(action+12),"trigger reaches route as bumper navigation");
                Check(nativeCalls==(registered?0:1),"custom route and native fallback each execute once");
            }
        }
    }
    Check(Probe::MenuAction(false,19)==19,"disabled remap passes through");
    Check(Probe::SubMenuAction(true,19)==7 && Probe::SubMenuAction(true,7)==-1,"submenu exception preserved");
    std::puts("Menu route admission and upstream remap policy passed.");
}
