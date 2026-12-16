#include "../src/radio_hud.hpp"
#include "../src/menu_shared_pause.hpp"
// No game, graphics, real profile or filesystem activity. Use the same native
// data model and Rust publication boundary that on_tick uses.
static int check_native_radio(){
    using namespace fm::menu;
    using List=std::vector<std::pair<std::string,std::string>>;
    List music{{"a/song.mp3","song.mp3"},{"b/song.mp3","song.mp3"}};
    List links{{"https://youtu.be/12345678901","First"},{"https://youtu.be/12345678902","Second"}};
    int saves=0,folders=0,adds=0,retries=0,moves=0,removes=0;
    std::map<std::string,std::string> data{{"volume","78"},{"station_name","Existing"},{"shuffle","0"}};
    Actions a;
    a.load=[&](auto& out){out=data;return true;};
    a.save=[&](const Field& f,const std::string& old,const std::string& v)->std::string{
        if(!valid(f,v) || f.tier==Tier::ini)return "Invalid";
        if((data.count(f.key)?data.at(f.key):f.def)!=old)return "Concurrent edit";
        ++saves;data[f.key]=v;return {};
    };
    a.save_batch=[&](const std::vector<SettingEdit>& edits)->std::string{
        auto next=data;
        for(const auto& edit:edits){
            const auto& f=*edit.field;
            if(!valid(f,edit.after) || f.tier==Tier::ini)return "Invalid";
            if((data.count(f.key)?data.at(f.key):f.def)!=edit.before)return "Concurrent edit";
            next[f.key]=edit.after;
        }
        data.swap(next);
        saves+=int(edits.size());
        return {};
    };
    std::string target;
    a.local_files=[&]{return music;};
    a.prepare_local_move=[&](auto key)->LocalMove{
        return [&,key]{++moves;target=key;music.pop_back();return std::string{};};
    };
    a.folder=[&]{++folders;return "Opened";};
    a.links=[&]{return links;};
    a.add=[&]{++adds;return "Added";};
    a.remove=[&](auto url){++removes;target=url;links.pop_back();return "Removed";};
    a.link_status=[](auto){return "Failed";};
    a.retry=[&](auto){++retries;return "Retrying";};
    a.paste=[](){return "paste";};
    a.pad_label=[](const std::string& key){return pad_name(parse_pad(key));};
    data["custom_logo"]="private.png";
    data["pad_wheel_vol_up"]="Y";data["pad_wheel_vol_down"]="X";data["pad_wheel_source"]="START";
    REQUIRE(integrated_radio_off("radio.custom = Off\r\n"));
    REQUIRE(!integrated_radio_off("; radio.custom = 0\nradio.custom=1"));
    REQUIRE(!integrated_radio_off(""));
    {
        using Panel=fm::pause_row::SharedPause;
        NativePane view;
        view.open(a); view.tab(1);
        const auto& items=view.items();
        const auto pos=unsigned(std::find_if(items.begin(),items.end(),[](const auto& r){return r.id=="files.open";})-items.begin());
        REQUIRE(pos<items.size());
        const auto token=items[pos].token;
        REQUIRE(Panel::dispatch(view,{Panel::select,pos,token}));
        REQUIRE(view.items().back().flags & NativeRow::child);
        REQUIRE(!Panel::dispatch(view,{Panel::select,pos,token}));
        REQUIRE(Panel::dispatch(view,{Panel::back,pos,view.items().back().token}));
        REQUIRE(!(view.items().back().flags & NativeRow::child));
        view.close();
        std::cout<<"PASS shared pause: library, stale command, back; integrated radio off guard.\n";
    }
    NativePane n;
    n.seed();
    const auto layout=n.items();
    REQUIRE(fm::pause_row::publish(n));
    n.open(a);
    n.tab(0);
    auto ix=[&](const std::string& key){
        auto& rows=n.items();
        return unsigned(std::find_if(rows.begin(),rows.end(),[&](auto& x){return key==x.id;})-rows.begin());
    };
    auto row=[&](const std::string& key){return n.items().at(ix(key));};
    auto change=[&](std::string key,int value=1){
        auto i=ix(key);
        if(i>=n.items().size() || !n.apply(i,value,n.items()[i].token))return false;
        return fm::pause_row::publish(n);
    };
    std::vector<std::string> titles;
    std::vector<std::string> first_sections;
    for(const auto& item:n.items()){
        REQUIRE(item.section!="EDITOR");
        if(titles.empty() || item.tab!=titles.back()){
            titles.push_back(item.tab);
            first_sections.push_back(item.section);
        }
    }
    const std::vector<std::string> wanted{"PLAYBACK","SOURCES","WORLD","APPEARANCE","CONTROLS","ADVANCED"};
    REQUIRE(titles==wanted);
    REQUIRE(first_sections.front()=="VOLUME" && first_sections[4]=="PRESET" && row("controls_preset").tab=="CONTROLS");
    REQUIRE(row("volume").enabled && row("shuffle").enabled);
    REQUIRE(row("volume").kind==NativeRow::slider && row("world_genre").kind==NativeRow::choice);
    REQUIRE(row("files.open").kind==NativeRow::action && row("station_name").kind==NativeRow::action);
    auto command=[&](unsigned event,std::string id){
        auto i=ix(id);
        return i<n.items().size() && n.command(event,i,n.items()[i].token) && fm::pause_row::publish(n);
    };
    int expected=0,hidden=0;
    for(const auto& f:fields()){
        auto i=ix(f.key);
        if(f.tier==Tier::ini){++hidden;REQUIRE(i==n.items().size());continue;}
        ++expected;
        REQUIRE(i<n.items().size());
        REQUIRE(row(f.key).help.find("Default:")!=std::string::npos);
        const auto help=row(f.key).help;
        REQUIRE(help.starts_with(f.description));
        REQUIRE(help.find("\n\nDefault: ")!=std::string::npos);
        REQUIRE(!help.ends_with(' ') && help.find("\n\n\n")==std::string::npos);
        REQUIRE(help.find("hook")==std::string::npos && help.find("INI")==std::string::npos);
        REQUIRE(help.find("Saves automatically.")==std::string::npos);
    }
    REQUIRE(!field("pad_scrub_hold") && ix("pad_scrub_hold")==n.items().size());
    REQUIRE(expected==72 && hidden==33);
    REQUIRE(row("volume").label=="Custom Radio (%)" && row("game_radio_volume").label=="Built-in stations (%)");
    REQUIRE(row("volume").help.find("100%")!=std::string::npos);
    REQUIRE(row("key_pause").label=="Play / pause: Pause");
    REQUIRE(row("key_next_source").label=="Next source: Page Down");
    REQUIRE(row("key_prev_source").help.ends_with("Default: Page Up"));
    REQUIRE(row("now_playing").help.find("\nEvery song:")!=std::string::npos);
    REQUIRE(row("spotify_player").help.find("\nWeb player:")!=std::string::npos);
    REQUIRE(row("world_genre").help.find("\nOff:")!=std::string::npos);
    std::cout<<"PASS menu copy: 72 settings; separate defaults, controls, options and tips.\n";
    REQUIRE(row("volume").current==78 && row("volume").help.find("90%")!=std::string::npos);
    REQUIRE(change("volume",62) && change("volume",63) && !saves);
    REQUIRE(n.update(UINT64_MAX) && saves==1 && data["volume"]=="63");
    REQUIRE(command(6,"volume") && n.typing() && n.input("38"));
    REQUIRE(change("fine") && change("more") && change("save") && data["volume"]=="39");
    REQUIRE(command(8,"volume") && data["volume"]=="90");
    REQUIRE(ix("yes")==n.items().size() && ix("no")==n.items().size());
    REQUIRE(!command(8,"volume") && (row("shuffle").flags & NativeRow::reset));
    // A later row changed on disk. The first row and the other tab stay
    // untouched, including the in-memory menu values.
    REQUIRE(change("volume",67) && n.update(UINT64_MAX));
    data["shuffle"]="1";
    const auto before_conflict=saves;
    REQUIRE(command(9,"volume") && saves==before_conflict && data["volume"]=="67");
    REQUIRE(row("volume").current==67 && data["station_name"]=="Existing");
    data["shuffle"]="0";
    REQUIRE(command(9,"volume") && data["shuffle"]=="1" && data["volume"]=="90");
    REQUIRE(data["station_name"]=="Existing");
    REQUIRE(ix("yes")==n.items().size() && ix("no")==n.items().size());
    const int before_reset=saves;
    REQUIRE(change("volume",33) && command(8,"volume") && row("volume").current==90);
    REQUIRE(!n.update(UINT64_MAX) && saves==before_reset && data["volume"]=="90");
    REQUIRE(command(6,"volume") && n.input("77") && change("default"));
    REQUIRE(!n.typing() && saves==before_reset && data["volume"]=="90");
    REQUIRE(!command(9,"shuffle") && !command(8,"shuffle"));
    REQUIRE(change("volume",89) && (row("volume").flags & NativeRow::reset_all));
    REQUIRE(change("volume",90) && !(row("volume").flags & (NativeRow::reset|NativeRow::reset_all)));
    REQUIRE(change("level_songs",0) && !row("level_target").enabled);
    REQUIRE(!change("world_share",55));
    n.tab(2);REQUIRE(change("world_genre",1) && !row("world_share").enabled);
    REQUIRE(!change("world_share",45));
    REQUIRE(row("world_share").help.find("Any taste first.")!=std::string::npos);
    REQUIRE(row("level_target").help.find("Even out song volume")!=std::string::npos);
    REQUIRE(change("world_genre",0) && change("world_share",45));
    n.tab(1);REQUIRE(data["world_share"]=="45");
    REQUIRE(change("files.open") && change("files.folder") && folders==1);
    REQUIRE(row("entry.0").help.find("a/song.mp3")!=std::string::npos);
    REQUIRE(change("entry.0") && change("item.remove") && !moves);
    REQUIRE(row("yes").help.find("move it back to the music folder")!=std::string::npos);
    auto stale=row("yes");
    REQUIRE(command(7,"no") && change("list") && !moves);
    REQUIRE(change("entry.1") && change("item.remove") && !n.apply(ix("yes"),1,stale.token) && !moves);
    REQUIRE(change("yes") && moves==1 && target=="b/song.mp3");
    REQUIRE(!change("yes") && change("refresh") && command(7,"refresh"));
    REQUIRE(row("links.open").help.find("public or unlisted")!=std::string::npos);
    REQUIRE(change("links.open"));
    REQUIRE(row("links.add").help.find("Private links")!=std::string::npos);
    REQUIRE(change("links.add") && adds==1 && change("entry.0"));
    n.update(UINT64_MAX);
    REQUIRE(change("links.retry") && retries==1);
    REQUIRE(change("item.remove"));n.tab(3);n.tab(1);REQUIRE(!change("yes") && !removes);
    REQUIRE(change("links.open") && change("entry.1") && change("item.remove") && change("yes"));
    REQUIRE(removes==1 && target=="https://youtu.be/12345678902");
    for(int i=0;i<300;i++)links.emplace_back(std::to_string(i),"Track "+std::to_string(i));
    REQUIRE(change("refresh") && change("next") && change("next") && change("entry.300"));
    REQUIRE(command(7,"list") && change("prev") && change("prev") && removes==1);
    links.resize(1);
    n.tab(3);
    REQUIRE(change("station_name") && n.typing() && n.input("Draft"));
    REQUIRE(row("cancel").enabled && row("save").enabled);
    REQUIRE(ix("picker")==n.items().size() && ix("append")==n.items().size());
    REQUIRE(row("save").label=="Save: Draft");
    {
        NativeEditorInput input;
        auto sample=[&](uint64_t time,int key=0){
            std::array<BYTE,256> keys{};
            if(key)keys[key]=0x80;
            input.sample(n,keys,time);
        };
        const auto token=row("save").token;
        REQUIRE(row("save").flags & NativeRow::typing);
        sample(1);
        sample(5,VK_BACK);sample(88,VK_BACK);
        REQUIRE(n.typing() && row("save").label=="Save: Draf");
        sample(415,VK_BACK);sample(470,VK_BACK);sample(471);
        REQUIRE(n.typing() && row("save").label=="Save: Dr");
        sample(480,VK_CONTROL);sample(500);
        REQUIRE(n.typing() && row("save").token==token);
        REQUIRE(n.input(narrow(L"Q F B \u0416")));
        sample(501,VK_BACK);sample(510);
        REQUIRE(n.typing() && row("save").label=="Save: DrQ F B ");
        REQUIRE(data["station_name"]=="Existing");
        sample(530,VK_ESCAPE);
        REQUIRE(!n.typing() && data["station_name"]=="Existing");
        REQUIRE(change("station_name") && n.input("Cancel on pad"));
        sample(705);
        const auto old_pad=g_pad_now,old_prev=g_pad_prev;
        g_pad_prev=0;g_pad_now=XINPUT_GAMEPAD_B;
        sample(733);
        g_pad_now=old_pad;g_pad_prev=old_prev;
        REQUIRE(!n.typing() && data["station_name"]=="Existing");
        REQUIRE(change("station_name") && n.input("New FM"));
        sample(800);sample(820,VK_RETURN);
        REQUIRE(!n.typing() && data["station_name"]=="New FM");
        REQUIRE(change("station_name") && n.input("Existing") && change("save"));
        REQUIRE(change("station_name") && n.input("Draft"));
    }
    REQUIRE(change("cancel") && data["station_name"]=="Existing");
    REQUIRE(change("station_name") && change("paste") && change("save") && data["station_name"]=="paste");
    REQUIRE(change("station_name") && n.input("Studio FM") && change("save") && data["station_name"]=="Studio FM");
    n.tab(4);
    REQUIRE(ix("key_menu")==n.items().size() && ix("pad_menu")==n.items().size());
    for(auto id:{"pad_wheel_vol_up","pad_wheel_vol_down","pad_wheel_source","volume_step",
                 "pad_wheel_next_track","pad_wheel_prev_track","scrub_step_seconds"})
        REQUIRE(row(id).section=="CONTROLLER - RADIO WHEEL" && row(id).tab=="CONTROLS");
    for(auto id:{"pad_next_track","pad_prev_track","pad_vol_up","pad_vol_down","pad_next_source","pad_prev_source"}){
        REQUIRE(row(id).tab=="ADVANCED" && row(id).section=="CONTROLLER - ANYTIME");
        REQUIRE(row(id).help.find("without opening the wheel")!=std::string::npos);
    }
    std::vector<std::string> controls,advanced;
    for(const auto& item:n.items()){
        if(item.tab=="CONTROLS" && (controls.empty() || controls.back()!=item.section))controls.push_back(item.section);
        if(item.tab=="ADVANCED" && (advanced.empty() || advanced.back()!=item.section))advanced.push_back(item.section);
        const auto spec=field(item.id);
        if(!spec)continue;
        if(spec->kind=="key")REQUIRE(item.section=="KEYBOARD SHORTCUTS" && item.tab=="CONTROLS");
        if(spec->kind=="pad" && !item.id.starts_with("pad_wheel_"))
            REQUIRE(item.tab=="ADVANCED" && item.section=="CONTROLLER - ANYTIME");
        if(spec->kind=="int" || spec->kind=="float")
            REQUIRE(item.kind==NativeRow::slider && (item.flags & NativeRow::exact));
    }
    REQUIRE(controls==std::vector<std::string>({"PRESET","CONTROLLER - RADIO WHEEL","KEYBOARD SHORTCUTS"}));
    REQUIRE(advanced==std::vector<std::string>({"AUDIO","PLAYBACK","YOUTUBE","SPOTIFY","APPLE MUSIC","TIDAL","CONTROLLER - ANYTIME"}));
    REQUIRE(n.items().size()==74);
    REQUIRE(change("key_vol_down") && change("record") && n.input("[",false,true) && change("save"));
    REQUIRE(change("key_vol_up") && change("record") && n.input("]",false,true) && change("save"));
    REQUIRE(command(8,"key_vol_up") && data["key_vol_up"]=="=" && data["key_vol_down"]=="[");
    REQUIRE(command(8,"key_vol_down") && data["key_vol_down"]=="-");
    REQUIRE(!(row("key_vol_up").flags & NativeRow::reset) && !(row("key_vol_down").flags & NativeRow::reset));
    REQUIRE(change("key_scrub_back") && change("record") && n.input("H",false,true) && change("save"));
    REQUIRE(change("key_scrub_fwd") && change("record") && n.input("G",false,true) && change("save"));
    REQUIRE(command(8,"key_scrub_back") && data["key_scrub_back"]=="U" && data["key_scrub_fwd"]=="G");
    REQUIRE(command(8,"key_scrub_fwd") && data["key_scrub_fwd"]=="O");
    REQUIRE(!(row("key_scrub_back").flags & NativeRow::reset) && !(row("key_scrub_fwd").flags & NativeRow::reset));
    REQUIRE(row("key_toggle").label=="Toggle Custom Radio: Unassigned");
    REQUIRE(!(row("key_toggle").flags & NativeRow::reset));
    REQUIRE(change("key_toggle") && change("record") && n.input("F8",false,true) && change("save"));
    REQUIRE(data["key_toggle"]=="F8" && command(8,"key_toggle") && data["key_toggle"].empty());
    REQUIRE(row("button_names").tab=="APPEARANCE" && row("button_names").section==row("show_controls").section);
    REQUIRE(row("pad_wheel_next_track").label.find(pad_name(parse_pad("UP")))!=std::string::npos);
    REQUIRE(row("pad_wheel_prev_track").label.find(pad_name(parse_pad("DOWN")))!=std::string::npos);
    REQUIRE(row("pad_vol_up").help.find(pad_name(parse_pad("Y")))!=std::string::npos);
    REQUIRE(row("wheel_volume").help.find(pad_name(parse_pad("X")))!=std::string::npos);
    // Wheel steps have a nonzero minimum. Native events are offsets, not the
    // numbers printed on the slider. Neither limit changes station volumes.
    for(const auto id:{"scrub_step_seconds","volume_step"}){
        const int limit=std::string(id)=="volume_step"?10:20;
        const auto& spec=*field(id);
        REQUIRE(spec.low==1 && spec.high==limit && spec.def=="5");
        REQUIRE(row(id).minimum==1 && row(id).maximum==limit-1 && row(id).current==4);
        REQUIRE(valid(spec,"1") && valid(spec,std::to_string(limit)));
        REQUIRE(!valid(spec,"0") && !valid(spec,std::to_string(limit+1)));
        REQUIRE(!change(id,-1) && !change(id,limit));
        REQUIRE(change(id,0) && n.update(UINT64_MAX) && data[id]=="1");
        REQUIRE(change(id,limit-1) && n.update(UINT64_MAX) && data[id]==std::to_string(limit));
        REQUIRE(command(8,id) && data[id]=="5");
    }
    REQUIRE(field("volume")->high==100 && field("game_radio_volume")->high==100);
    REQUIRE(change("wheel_volume",0) && !row("pad_wheel_vol_up").enabled && row("pad_vol_up").enabled);
    REQUIRE(!row("volume_step").enabled && !change("volume_step",3));
    REQUIRE(row("scrub_step_seconds").enabled && row("scrub_step_seconds").minimum==1 &&
            row("scrub_step_seconds").maximum==19);
    REQUIRE(row("scrub_step_seconds").help.find("R2: Fast-forward")!=std::string::npos);
    REQUIRE(row("scrub_step_seconds").help.find("L2: Rewind")!=std::string::npos);
    REQUIRE(row("key_scrub_back").help.find("wheel can stay closed")==std::string::npos);
    REQUIRE(row("key_scrub_fwd").help.find("wheel or speaker screen")!=std::string::npos);
    REQUIRE(change("scrub_step_seconds",7) && n.update(UINT64_MAX) && data["scrub_step_seconds"]=="8");
    REQUIRE(row("pad_wheel_next_track").enabled && row("pad_wheel_prev_track").enabled);
    REQUIRE(change("pad_wheel_next_track") && change("record") && n.input("RIGHT",false,true) && change("save"));
    REQUIRE(data["pad_wheel_next_track"]=="RIGHT");
    REQUIRE(change("wheel_volume",1) && row("pad_wheel_vol_up").enabled);
    // Controls preset: a choice at the top of Controls. Its shortcuts replace the rows, which stay
    // read-only until Custom is chosen again; the hold times still apply and stay editable.
    REQUIRE(row("controls_preset").kind==NativeRow::choice && row("controls_preset").label=="Controls preset: Custom");
    REQUIRE(change("controls_preset",2) && data["controls_preset"]=="xbox");
    REQUIRE(row("controls_preset").label=="Controls preset: Xbox");
    REQUIRE(row("controls_preset").help.find("Restart the game after choosing a preset")!=std::string::npos);
    REQUIRE(!row("pad_wheel_next_track").enabled && !row("key_pause").enabled && !row("pad_wheel_pause").enabled);
    REQUIRE(row("pad_wheel_next_track").help.find("Set Controls preset to Custom")!=std::string::npos);
    REQUIRE(row("source_hold_seconds").enabled && row("pause_hold_seconds").enabled);
    REQUIRE(!change("pad_wheel_next_track"));
    REQUIRE(command(8,"controls_preset") && data["controls_preset"]=="custom" && row("pad_wheel_next_track").enabled);
    REQUIRE(data["pad_wheel_next_track"]=="RIGHT");
    REQUIRE(change("controls_preset",1) && row("controls_preset").label=="Controls preset: Automatic");
    REQUIRE(command(8,"controls_preset") && data["controls_preset"]=="custom");
    for(auto id:{"pad_wheel_hold_next_source","pad_wheel_hold_prev_source","pad_wheel_pause","pad_wheel_hold_repeat",
                 "source_hold_seconds","pause_hold_seconds"})
        REQUIRE(row(id).section=="CONTROLLER - RADIO WHEEL" && row(id).tab=="CONTROLS");
    REQUIRE(row("pad_wheel_pause").label=="Play / pause (hold): Unassigned");
    // Hold times move in half seconds on the slider; Select allows any tenth.
    REQUIRE(row("pause_hold_seconds").minimum==0 && row("pause_hold_seconds").maximum==100 &&
            row("pause_hold_seconds").step==5 && row("pause_hold_seconds").current==20);
    REQUIRE(row("source_hold_seconds").current==40 && row("source_hold_seconds").label=="Source hold (seconds)");
    REQUIRE(change("pause_hold_seconds",15) && n.update(UINT64_MAX) && data["pause_hold_seconds"]=="1.5");
    REQUIRE(change("source_hold_seconds",0) && n.update(UINT64_MAX) && data["source_hold_seconds"]=="0");
    REQUIRE(command(8,"pause_hold_seconds") && data["pause_hold_seconds"]=="2");
    REQUIRE(command(8,"source_hold_seconds") && data["source_hold_seconds"]=="4");
    REQUIRE(change("key_pause") && n.recording().empty() && change("record") && n.recording()=="key");
    REQUIRE(ix("picker")==n.items().size() && ix("paste")==n.items().size() && ix("save")==n.items().size());
    REQUIRE(command(7,"listen") && n.recording().empty() && !data.count("key_pause"));
    REQUIRE(change("record") && n.input("F5",false,true) && !data.count("key_pause"));
    REQUIRE(change("save") && data["key_pause"]=="F5");
    REQUIRE(!change("pad_next_track") && !change("pad_pause"));
    n.tab(5);
    for(auto id:{"pad_pause","pad_next_track","pad_prev_track"}){
        REQUIRE(field(id)->def.empty() && row(id).label.ends_with(": Unassigned"));
        REQUIRE(!(row(id).flags & NativeRow::reset));
    }
    REQUIRE(change("pad_pause") && ix("clear")==n.items().size() && change("record"));
    REQUIRE(n.input("L1+X",false,true) && change("save") && data["pad_pause"]=="L1+X");
    REQUIRE(change("pad_pause") && change("clear") && change("cancel") && data["pad_pause"]=="L1+X");
    REQUIRE(change("pad_pause") && change("clear") && change("save") && data["pad_pause"].empty());
    REQUIRE(change("pad_pause") && change("record") && n.input("L1",false,true));
    REQUIRE(change("save") && data["pad_pause"]=="L1");
    n.tab(5);
    REQUIRE(change("pad_next_track") && change("record") && n.input("L1+CIRCLE",false,true) && change("save"));
    REQUIRE(data["pad_next_track"]=="L1+CIRCLE");
    REQUIRE(row("now_playing_seconds").minimum==500 && row("now_playing_seconds").step==100);
    REQUIRE(row("now_playing_seconds").maximum==9500 && !change("now_playing_seconds",9501));
    REQUIRE(change("now_playing_seconds",9500) && n.update(UINT64_MAX) && data["now_playing_seconds"]=="10");
    REQUIRE(command(6,"now_playing_seconds") && n.input("10.1") && change("save"));
    REQUIRE(n.typing() && change("cancel") && data["now_playing_seconds"]=="10");
    REQUIRE(change("now_playing_seconds",0) && n.update(UINT64_MAX) && data["now_playing_seconds"]=="0.5");
    REQUIRE(change("now_playing_seconds",3800) && n.update(UINT64_MAX) && data["now_playing_seconds"]=="4.3");
    REQUIRE(row("youtube_cache_mb").step==256 && row("youtube_cache_mb").maximum==16384);
    REQUIRE(change("youtube_cache_mb",4096) && !n.typing() && n.update(UINT64_MAX));
    REQUIRE(data["youtube_cache_mb"]=="4096");
    REQUIRE(command(6,"youtube_cache_mb") && change("preset",1) && change("save"));
    REQUIRE(data["youtube_cache_mb"]=="1024");
    // The last preset is ordinary. A larger exact value warns before the write,
    // without shrinking the accepted range or turning a cancelled edit into a save.
    auto warned=[&](const char* id){return row(id).help.find("Warning:")!=std::string::npos;};
    REQUIRE(command(6,"youtube_cache_mb") && n.input("16384") && !warned("save"));
    REQUIRE(change("cancel") && command(6,"youtube_cache_mb") && n.input("16385") && warned("save"));
    REQUIRE(data["youtube_cache_mb"]=="1024" && change("cancel") && !warned("youtube_cache_mb"));
    REQUIRE(command(6,"youtube_cache_mb") && n.input("1000000") && warned("save"));
    REQUIRE(change("save") && data["youtube_cache_mb"]=="1000000" && warned("youtube_cache_mb"));
    REQUIRE(row("youtube_cache_mb").maximum==1000000 && !valid(*field("youtube_cache_mb"),"1000001"));
    REQUIRE(change("youtube_cache_mb",16384) && !warned("youtube_cache_mb") && n.update(UINT64_MAX));
    REQUIRE(command(6,"youtube_cache_mb") && n.typing() && n.input("2359"));
    REQUIRE(change("save") && data["youtube_cache_mb"]=="2359");
    // Preload rows follow their mode, and the size slider ends at the cache size.
    REQUIRE(row("youtube_preload").label=="Preload: Off" && !row("youtube_preload_mb").enabled);
    REQUIRE(row("youtube_preload_mb").help.find("Set Preload to Size first.")!=std::string::npos);
    REQUIRE(change("youtube_preload",2) && data["youtube_preload"]=="size");
    REQUIRE(row("youtube_preload_mb").enabled && !row("youtube_preload_songs").enabled);
    REQUIRE(row("youtube_preload_mb").maximum==2359-50 && row("youtube_preload_mb").step==50);
    REQUIRE(change("youtube_preload",1) && row("youtube_preload_songs").enabled && !row("youtube_preload_mb").enabled);
    REQUIRE(change("youtube_preload",0) && data["youtube_preload"]=="off");
    REQUIRE(ix("custom_logo")==n.items().size() && !change("custom_logo"));
    REQUIRE(data["custom_logo"]=="private.png");
    // UIMeter and its number both read Value. No negative lower bounds
    // or signed values may reach the native percentage track.
    for(auto id:{"music_boost","level_target","spotify_boost","apple_music_boost"}){
        const auto m=row(id);
        REQUIRE(m.kind==NativeRow::slider && m.minimum==0 && m.maximum==100 && m.step==1);
        REQUIRE(m.flags & NativeRow::exact);
    }
    REQUIRE(row("music_boost").current==60 && row("music_boost").label=="Music boost: +6 dB");
    REQUIRE(row("level_target").current==80 && row("level_target").label=="Target loudness: -12 LUFS");
    REQUIRE(row("spotify_boost").current==40 && row("spotify_boost").label=="Spotify boost: 0 dB");
    REQUIRE(row("spotify_player").help.find("direction")!=std::string::npos);
    REQUIRE(row("spotify_player").help.find("browser")!=std::string::npos);
    REQUIRE(change("music_boost",0) && n.update(UINT64_MAX) && data["music_boost"]=="-12");
    REQUIRE(change("music_boost",100) && n.update(UINT64_MAX) && data["music_boost"]=="18");
    REQUIRE(change("music_boost",40) && n.update(UINT64_MAX) && data["music_boost"]=="0");
    REQUIRE(change("music_boost",20) && n.update(UINT64_MAX) && data["music_boost"]=="-6");
    REQUIRE(command(6,"music_boost") && n.input("-5.6") && change("save"));
    REQUIRE(row("music_boost").help.find("-5.6 dB")!=std::string::npos);
    REQUIRE(row("music_boost").label=="Music boost: -5.6 dB" && row("music_boost").current==21);
    n.tab(0);REQUIRE(data["music_boost"]=="-5.6");
    REQUIRE(change("level_songs",1));n.tab(5);
    REQUIRE(change("level_target",0) && n.update(UINT64_MAX) && data["level_target"]=="-20");
    REQUIRE(change("level_target",100) && n.update(UINT64_MAX) && data["level_target"]=="-10");
    REQUIRE(command(6,"level_target") && n.input("-9.9") && change("save"));
    REQUIRE(n.typing() && change("cancel") && data["level_target"]=="-10");
    n.tab(1);REQUIRE(change("apple_music",1));n.tab(5);
    for(auto id:{"music_boost","level_target","spotify_boost","apple_music_boost"}){
        const auto* spec=field(id);
        REQUIRE(!change(id,-1) && !change(id,101));
        for(int pc=0;pc<=100;++pc){
            REQUIRE(change(id,pc) && n.update(UINT64_MAX));
            const auto expected=spec->low+(spec->high-spec->low)*pc/100.;
            REQUIRE(row(id).current==pc && std::abs(std::stod(data[id])-expected)<0.000001);
        }
        REQUIRE(command(8,id) && data[id]==spec->def);
    }
    REQUIRE(change("spotify_player",2) && !row("spotify_boost").enabled && !row("spotify_launch").enabled);
    REQUIRE(row("spotify_boost").help.find("Automatic or Desktop app")!=std::string::npos);
    REQUIRE(change("spotify_player",0) && row("spotify_boost").enabled);
    REQUIRE(row("apple_music_player").enabled && row("apple_music_boost").enabled);
    REQUIRE(change("apple_music_player",2) && !row("apple_music_boost").enabled && !row("apple_music_launch").enabled);
    REQUIRE(row("apple_music_boost").help.find("Automatic, Desktop app or App window")!=std::string::npos);
    REQUIRE(change("apple_music_player",3) && row("apple_music_boost").enabled && row("apple_music_launch").enabled);
    REQUIRE(change("apple_music_player",0));
    n.tab(1);REQUIRE(change("apple_music",0));n.tab(5);
    REQUIRE(!row("apple_music_player").enabled);
    std::cout<<"PASS native audio meters: 303 positions, signed labels, exact entry, reset and Spotify / Apple Music routing.\n";
    n.tab(0);
    data["shuffle"]="external";REQUIRE(change("shuffle",0) && data["shuffle"]=="external");
    REQUIRE(row("shuffle").help.find("Concurrent edit")!=std::string::npos);
    n.close();
    int writes=saves;
    a.audio=[](){return AudioPath::fallback;};
    n.open(a);
    REQUIRE(!row("music_boost").enabled && !row("world_genre").enabled);
    REQUIRE(row("music_boost").help.find("through the game")!=std::string::npos);
    REQUIRE(row("music_boost").help.find("Select to")==std::string::npos);
    for(unsigned i=0;i<6;++i){n.tab(i);REQUIRE(fm::pause_row::publish(n));}
    REQUIRE(layout.size()==n.items().size());
    for(size_t i=0;i<layout.size();++i)REQUIRE(n.items()[i].id==layout[i].id);
    n.close();
    a.load=[](auto&){return false;};n.open(a);n.tab(0);
    REQUIRE(!change("volume",50) && !command(8,"volume"));
    n.close();REQUIRE(writes==saves && music.size()==1 && links.size()==1);
    a.load=[&](auto& out){out=data;return true;};
    data["volume"]="31";data["shuffle"]="0";data["private_test"]="keep";
    n.open(a);n.tab(0);
    REQUIRE(command(9,"volume") && ix("yes")==n.items().size());
    REQUIRE(data["volume"]=="90" && data["shuffle"]=="1" && data["private_test"]=="keep");
    REQUIRE(moves==1 && removes==1);
    REQUIRE(!command(9,"volume") && !command(8,"volume"));
    REQUIRE(data["station_name"]=="Studio FM" && data["world_share"]=="45" && data["key_pause"]=="F5");
    REQUIRE(data["custom_logo"]=="private.png" && data["youtube_cache_mb"]=="2359");
    n.tab(1);
    REQUIRE(!command(9,"files.open") && change("spotify",0));
    REQUIRE(!command(8,"links.open") && command(9,"files.open") && ix("yes")==n.items().size());
    REQUIRE(data["spotify"]=="1" && !command(9,"files.open"));
    REQUIRE(links.size()==1 && music.size()==1 && data["station_name"]=="Studio FM");
    n.tab(5);
    REQUIRE(command(9,"youtube_cache_mb") && ix("yes")==n.items().size());
    REQUIRE(data["custom_logo"]=="private.png" && data["pad_wheel_vol_down"]=="X");
    REQUIRE(data["pad_wheel_next_track"]=="RIGHT" && data["pad_next_track"].empty() && data["pad_pause"].empty());
    REQUIRE(data["scrub_step_seconds"]=="8" && !change("scrub_step_seconds",1));
    n.tab(4);
    REQUIRE(command(9,"wheel_volume") && ix("yes")==n.items().size());
    REQUIRE(data["custom_logo"]=="private.png" && data["pad_wheel_vol_down"]=="B");
    REQUIRE(data["pad_wheel_next_track"]=="UP" && data["scrub_step_seconds"]=="5");
    n.close();
    data.clear();data["spotify_boost"]="0.0";
    n.open(a);
    for(const auto& x:n.items())REQUIRE(!(x.flags & (NativeRow::reset|NativeRow::reset_all)));
    n.close();
    {
        const auto old_prompts=g_pad_prompts;
        const int old_names=g_cfg.button_names;
        g_cfg.button_names=0;
        a.xbox_prompts=xbox_names;
        data={{"scrub_step_seconds","600"},{"volume_step","100"},{"pad_wheel_source","SQUARE"},
              {"pad_pause","RB+X"},{"now_playing_seconds","0.1"},{"level_target","-5"}};
        const auto before=data;
        const auto old_saves=saves;
        g_pad_prompts.update(parse_pad("SQUARE"),0,true,false);
        n.open(a);n.tab(4);
        REQUIRE(row("scrub_step_seconds").current==19 && row("volume_step").current==9);
        REQUIRE(row("now_playing_seconds").current==0 && row("level_target").current==100);
        REQUIRE(row("level_target").label=="Target loudness: -10 LUFS");
        REQUIRE(row("wheel_volume").help.find("Step: 10%")!=std::string::npos);
        REQUIRE(row("pad_wheel_source").label=="Next source: Square");
        REQUIRE(row("pad_pause").label=="Play / pause: R1 + Square");
        REQUIRE(parse_pad("SQUARE")==parse_pad("X"));
        n.close();
        g_pad_prompts.update(0,parse_pad("X"),false,true);
        n.open(a);n.tab(4);
        REQUIRE(row("pad_wheel_source").label=="Next source: X");
        REQUIRE(row("scrub_step_seconds").help.find("RT: Fast-forward\nLT: Rewind")!=std::string::npos);
        REQUIRE(row("scrub_step_seconds").help.find("R2:")==std::string::npos);
        REQUIRE(row("pad_pause").label=="Play / pause: RB + X");
        REQUIRE(row("pad_wheel_vol_down").label=="Volume down: B");
        REQUIRE(row("pad_wheel_vol_up").label=="Volume up: Y");
        n.close();
        REQUIRE(data==before && saves==old_saves);
        a.xbox_prompts={};
        g_pad_prompts=old_prompts;
        g_cfg.button_names=old_names;
        std::cout<<"PASS wheel caps: 1-20 s, 1-10 points; old values preserved, auto PS/Xbox labels.\n";
    }
    {
        using fm::hud::route;
        using fm::hud::Route;
        REQUIRE(route(5000,0,5000)==Route::layers);           // unbound or failed
        REQUIRE(route(5000,5000,5000)==Route::bridge);
        REQUIRE(route(6499,5000,6480)==Route::bridge);        // short hitch
        REQUIRE(route(6500,5000,5000)==Route::waiting);       // whole game frozen
        REQUIRE(route(6500,5000,6150)==Route::waiting);       // stale game updates
        REQUIRE(route(6500,5000,6480)==Route::layers);        // host stopped dispatching
        REQUIRE(route(605000,5000,604990)==Route::layers);    // no permanent latch
        REQUIRE(route(605001,605001,604990)==Route::bridge);  // automatic handoff
        REQUIRE(route(605001,605002,604990)==Route::bridge);  // renderer raced clock
        std::cout<<"PASS HUD routing: unbound, live, hitch, freeze, stale, resumed.\n";
    }
    // Exercise both cards together with exaggerated metadata on the radios' safe area.
    for(const float w:{1280.f,1920.f,2560.f}){
        const float h=w*9.f/16;
        fm::OverlayState hud;
        hud.controls_title="CUSTOM RADIO CONTROLS";
        hud.controls=controls_list(true);
        REQUIRE(!hud.controls.empty());
        hud.controls.resize(10,{"Previous song","F10","L1 + R2"});
        hud.controls[0]={"Skip","END","D-pad Left + Triangle"};
        // Both renderers sample the inventory audio timeline, including when
        // the progress bar is enabled but the user has hidden the legend.
        auto& motion=hud.wheel_fade;
        hud.wheel_open=true;
        motion.begin(1000);
        REQUIRE(motion.sample(1000)==0 && motion.sample(1099)==0 && motion.sample(1100)==0);
        REQUIRE(std::abs(motion.sample(1150)-.506f)<.002f && motion.sample(1200)==1);
        float previous=0;
        for(uint64_t t=1000;t<=1200;++t){
            const float alpha=motion.sample(t);
            REQUIRE(alpha>=previous && alpha<=1);
            previous=alpha;
        }
        auto bar_only=hud;
        bar_only.wheel_open=false;bar_only.controls.clear();
        REQUIRE(bar_only.wheel_fade.sample(1150)==motion.sample(1150));
        motion.end(1300);
        REQUIRE(motion.sample(1300)==1 && motion.sample(1310)<1);
        REQUIRE(std::abs(motion.sample(1350)-.494f)<.002f);
        REQUIRE(motion.sample(1400)==0 && motion.sample(1450)==0);
        motion.begin(1500);
        motion.end(1550); // quick tap never reaches the details phase
        REQUIRE(motion.sample(1600)==0 && motion.sample(1700)==0);
        motion.begin(1800);
        motion.end(1950);
        const float interrupted=motion.sample(1980);
        REQUIRE(interrupted>0 && interrupted<.51f);
        motion.begin(1980);
        REQUIRE(motion.sample(1980)==interrupted && motion.sample(2080)==1);
        for(int i=0;i<150;++i)hud.np_title+="\xD0\x96";
        hud.np_artist="Artist";
        auto measure=[h](fm::hud::Face f,const std::string& t){
            const float em=h*(f==fm::hud::button?.02f:f==fm::hud::body?.023f:.027f);
            return fm::hud::Size{em*.56f*float(t.size()),em};
        };
        auto cards=fm::hud::layout(hud,w,h,true,true,measure);
        REQUIRE(cards.controls.labels.size()>=1+hud.controls.size());
        const auto& glyphs=cards.controls.glyphs;
        REQUIRE(glyphs.size()>=3 && std::string(glyphs[0].image)=="kbd-end" &&
            std::string(glyphs[1].image)=="ps-left" && std::string(glyphs[2].image)=="ps-y");
        for(const auto& icon:glyphs)REQUIRE(icon.x>=0 && icon.x+icon.w<=cards.controls.w &&
            icon.y>=0 && icon.y+icon.h<=cards.controls.h);
        auto xb=hud;xb.xbox_names=true;xb.controls={{"Skip","A","LB + A"},{"Pause","PAUSE",""}};
        const auto test=fm::hud::layout(xb,w,h,true,false,measure);
        const auto& icons=test.controls.glyphs;
        REQUIRE(icons.size()==4 && icons[0].keyboard && !icons[0].image && !icons[2].keyboard);
        REQUIRE(std::string(icons[1].image)=="xbox-lb" && std::string(icons[2].image)=="xbox-a");
        REQUIRE(!icons[3].image && icons[3].w>icons[3].tw);
        int shapes=0,texts=0;
        for(const auto& g:glyphs)fm::hud::keycap(g,
            [&](float,float,float,float,float,float){++shapes;},
            [&](float,float,const std::string&){++texts;});
        REQUIRE(shapes>int(glyphs.size())*2 && texts<int(glyphs.size()));

        REQUIRE(cards.track.labels.size()==3 && cards.track.y+cards.track.h<cards.controls.y);
        REQUIRE(fm::hud::card_px(w,h)==int(std::lround(h*.020f)));
        REQUIRE(std::abs(cards.controls.y+cards.controls.h-h*.955f)<.01f);
        const auto solo=fm::hud::layout(hud,w,h,false,true,measure);
        REQUIRE(std::abs(solo.track.y+solo.track.h-h*.695f)<.01f);
        const auto fixed=fm::hud::layout(hud,w,h,true,false,measure);
        REQUIRE(fixed.controls.y==cards.controls.y && fixed.controls.h==cards.controls.h);

        auto visible=hud;
        visible.corners.map=fm::WheelHud::shown;
        const auto map=fm::hud::layout(visible,w,h,true,true,measure);
        const auto radar=fm::hud::Obstacles(visible.corners,w,h).map;
        REQUIRE(map.controls.y+map.controls.h<radar.y);
        REQUIRE(map.controls.w==cards.controls.w && map.controls.h==cards.controls.h);
        REQUIRE(map.track.h==cards.track.h && map.track.w==cards.track.w);
        REQUIRE(fm::hud::layout(visible,w,h,false,true,measure).track.y==solo.track.y);
        visible.corners.gps=fm::WheelHud::shown;
        REQUIRE(fm::hud::layout(visible,w,h,true,true,measure).controls.y<map.controls.y);
        visible.corners.map=visible.corners.gps=fm::WheelHud::hidden;
        visible.corners.scale=1.5f;
        REQUIRE(fm::hud::layout(visible,w,h,true,true,measure).controls.y==cards.controls.y);

        auto right=hud;right.np_x=.95f;right.np_y=1;
        right.corners.map=fm::WheelHud::shown;
        const auto rightCards=fm::hud::layout(right,w,h,false,true,measure);
        REQUIRE(std::abs(rightCards.track.y+rightCards.track.h-h)<.01f);
        right.corners.vehicle=fm::WheelHud::shown;
        const auto shifted=fm::hud::layout(right,w,h,false,true,measure);
        REQUIRE(shifted.track.y+shifted.track.h<fm::hud::Obstacles(right.corners,w,h).vehicle.y);
        auto left=hud;left.corners.vehicle=fm::WheelHud::shown;
        REQUIRE(fm::hud::layout(left,w,h,true,true,measure).controls.y==cards.controls.y);
        REQUIRE(fm::hud::layout(left,w,h,false,true,measure).track.y==solo.track.y);
        auto present=corner_visibility([](uint32_t key){
            if(key==vise::game::joaat32("hud_radar"))return fm::WheelHud::shown;
            if(key==vise::game::joaat32("hud_stat_info_panel"))return fm::WheelHud::hidden;
            return fm::WheelHud::unknown;
        });
        REQUIRE(present.map==fm::WheelHud::shown && present.gps==fm::WheelHud::unknown &&
                present.vehicle==fm::WheelHud::hidden);
        // A host can report no separate HUD slots at all. Enter a car,
        // open quick-select and release it with the same song still visible.
        fm::hud::CornerTracker tracker;
        auto car=hud;
        car.corners.context=tracker.update(1000,true,false,false,0);
        REQUIRE(car.corners.radar_space() && !car.corners.name_space());
        car.corners.context=tracker.update(3000,true,true,true,2800);
        REQUIRE(car.corners.stats_space() && !car.corners.radar_space());
        const auto inWheel=fm::hud::layout(car,w,h,true,true,measure);
        REQUIRE(inWheel.controls.y==cards.controls.y && inWheel.track.y==cards.track.y);
        REQUIRE(fm::hud::layout(car,w,h,false,true,measure).track.y==solo.track.y);
        car.corners.context=tracker.update(5200,true,true,false,2800);
        REQUIRE(car.corners.name_space() && !car.corners.stats_space());
        const auto released=fm::hud::layout(car,w,h,false,true,measure);
        // Independently measured upper edge of the left vehicle name at 1440p.
        REQUIRE(released.track.y+released.track.h<932.f*h/1440.f);
        REQUIRE(released.track.y+released.track.h>910.f*h/1440.f);
        REQUIRE(released.track.w==solo.track.w && released.track.h==solo.track.h);
        car.corners.map=fm::WheelHud::hidden;
        REQUIRE(fm::hud::layout(car,w,h,false,true,measure).track.y==solo.track.y);
        car.corners.map=fm::WheelHud::unknown;
        auto elsewhere=car;elsewhere.np_x=.65f;
        REQUIRE(fm::hud::layout(elsewhere,w,h,false,true,measure).track.y==solo.track.y);
        car.corners.context=tracker.update(11201,true,true,false,2800);
        REQUIRE(car.corners.name_space());
        car.corners.context=tracker.update(11202,true,true,false,11202);
        REQUIRE(!car.corners.name_space());
        REQUIRE(fm::hud::layout(car,w,h,false,true,measure).track.y==solo.track.y);
        car.corners.context=tracker.update(12000,true,false,false,11999);
        REQUIRE(car.corners.name_space());
        car.corners.context=tracker.update(12001,false,false,false,11999);
        REQUIRE(!car.corners.name_space() && !car.corners.stats_space());
        car.corners.context=tracker.update(12002,false,false,true,11999);
        REQUIRE(!car.corners.radar_space() && !car.corners.stats_space());
        REQUIRE(fm::hud::layout(car,w,h,true,true,measure).controls.y==cards.controls.y);
        RadarPlacement p;
        p.parse("[picture]\nhud_scale = 125%\nhud_placement = screen edges\n");
        REQUIRE(p.scale==1.25f && p.edges);
        p.parse("hud_scale = 1.5\n");REQUIRE(p.scale==1.5f);
        p.parse("hud_scale = 125%%\n");REQUIRE(p.scale==1.f);
        p.parse("hud_scale = nan\n");REQUIRE(p.scale==1.f);
        REQUIRE(cards.track.labels[2].text=="ARTIST" && hud.np_artist=="Artist");
        REQUIRE(cards.controls.labels[1].text=="SKIP" && hud.controls[0].action=="Skip");
        REQUIRE(fm::hud::caption("PTSD (Edit)")=="PTSD (EDIT)");
        auto& clipped=cards.track.labels[1].text;
        REQUIRE(clipped.size()%2==1 && clipped.substr(clipped.size()-3)=="...");
        for(auto panel:{&cards.track,&cards.controls}){
            REQUIRE(panel->x>=0 && panel->y>=0 && panel->x+panel->w<=w && panel->y+panel->h<=h);
            for(auto& l:panel->labels)REQUIRE(l.x>=0 && l.y>=0 && l.x+l.width<=panel->w && l.y+l.height<=panel->h);
        }
        hud.np_artist.clear();hud.np_y=0;hud.np_x=1;
        cards=fm::hud::layout(hud,w,h,false,true,measure);
        REQUIRE(cards.track.labels.size()==2 && !cards.controls.h && !cards.track.y && cards.track.x+cards.track.w<=w);
    }
    {
        const auto saved=g_cfg;
        const auto old_pad=g_pad_now,old_prev=g_pad_prev;
        g_cfg=Config{};
        g_cfg.pad_next_track=g_cfg.pad_prev_track=0;
        g_cfg.show_controls=g_cfg.wheel_volume=g_cfg.song_bar=false;
        const WORD left=parse_pad("LEFT"),up=parse_pad("UP"),down=parse_pad("DOWN");
        REQUIRE(g_cfg.pad_wheel_next_track==up && g_cfg.pad_wheel_prev_track==down);
        g_pad_prev=left;g_pad_now=left|up;
        REQUIRE(track_step(false,false,true,970,1000)==1);
        REQUIRE(track_step(true,false,true,970,1000)==1);
        REQUIRE(!track_step(false,false,false,970,1000));
        REQUIRE(!track_step(false,false,true,0,1000));
        REQUIRE(!track_step(false,false,true,800,1000));
        g_pad_prev=g_pad_now;
        REQUIRE(!track_step(false,false,true,970,1000));
        g_pad_prev=left;g_pad_now=left|down;
        REQUIRE(track_step(false,false,true,970,1000)==-1);
        g_pad_prev=0;g_pad_now=up;
        REQUIRE(track_step(false,false,true,970,1000)==1);
        REQUIRE(!track_step(false,false,true,400,1000));
        REQUIRE(track_step(false,true,false,0,1000)==-1);
        g_pad_now=up|down;
        REQUIRE(!track_step(false,false,true,970,1000));
        auto hint=[](bool speaker,const std::string& name){
            for(const auto& item:controls_list(!speaker,speaker))if(item.action==name)return item.buttons;
            return std::string();
        };
        REQUIRE(hint(false,"Next song")==pad_name(up) && hint(false,"Previous song")==pad_name(down));
        REQUIRE(hint(true,"Next song")==pad_name(up) && hint(true,"Previous song")==pad_name(down));
        REQUIRE(hint(true,"Volume up").empty());
        g_cfg.wheel_volume=true;
        for(bool speaker:{false,true}){
            REQUIRE(hint(speaker,"Volume up")==pad_name(g_cfg.pad_wheel_vol_up));
            REQUIRE(hint(speaker,"Volume down")==pad_name(g_cfg.pad_wheel_vol_down));
            bool previous=false;
            for(const auto& item:controls_list(!speaker,speaker,2))
                if(item.action=="Previous source")previous=item.keyboard==key_label(g_cfg.key_prev);
            REQUIRE(previous);
            for(const auto& item:controls_list(!speaker,speaker,1))
                REQUIRE(item.action!="Next source" && item.action!="Previous source");
        }
        {
            WheelKeys b;
            b.parse("DpadLeft=F5,Mouse4 # list\nradio_wheel = \n");
            REQUIRE(b.radio.empty() && b.arrows==std::vector<int>({VK_F5,VK_XBUTTON1}));
            b.parse("dpadleft=Z\n");
            REQUIRE(b.arrows.size()==1 && b.arrows[0]=='Z');
            b.parse("[vehicle]\nJ=toggle:key:F15 toggle:layer:radio # renamed\n[radio : -]\nMouse2=layer:radio_tabs\n",true);
            REQUIRE(b.arrows.empty() && b.radio.empty() && b.toggles.size()==1 && b.toggles[0]=='J');
            using fm::WheelHud;
            REQUIRE(!b.toggle(true,true,WheelHud::hidden,100));
            REQUIRE(b.toggle(true,false,WheelHud::shown,310));
            REQUIRE(b.toggle(true,false,WheelHud::shown,1520));
            REQUIRE(!b.toggle(true,true,WheelHud::shown,1600));
            REQUIRE(!b.toggle(true,false,WheelHud::shown,1800));
            REQUIRE(!b.toggle(true,true,WheelHud::unknown,2100));
            REQUIRE(!b.toggle(false,false,WheelHud::hidden,2200));
            REQUIRE(!b.toggle(true,false,WheelHud::shown,2300));
            std::cout<<"PASS wheel mappings: controls.ini, DpadLeft, mouse alias, unbound and TrueKeys toggle/close.\n";
        }
        WheelKeys keys;
        keys.parse("radio_wheel = K, O ; override\ndpad_left = LEFT\n");
        REQUIRE(keys.radio.size()==2 && keys.radio[0]=='K' && keys.radio[1]=='O');
        REQUIRE(keys.arrows.size()==1 && keys.arrows.front()==VK_LEFT);
        {
            using fm::WheelHud;
            WheelSession car;
            // Pre-open queries: holding the button alone must not even start
            // the timer. Vary the hold time instead of assuming a threshold.
            for(uint64_t t=100;t<730;t+=10){
                REQUIRE(!car.update(true,true,true,t,t,WheelHud::hidden));
                REQUIRE(!car.first && !car.visible && !car.fade.sample(t));
            }
            REQUIRE(car.update(true,true,true,730,730,WheelHud::shown));
            REQUIRE(car.update(true,true,true,830,830,WheelHud::shown));
            REQUIRE(car.visible && car.fade.edge==730 && !car.fade.sample(830));
            REQUIRE(car.update(true,true,true,930,930,WheelHud::shown) && car.fade.sample(930)==1);
            REQUIRE(!car.update(true,true,false,940,940,WheelHud::shown) && car.fade.edge==940);
            REQUIRE(!car.update(true,true,false,995,995,WheelHud::hidden) && car.fade.edge==940);
            REQUIRE(!car.update(true,true,false,1040,1040,WheelHud::hidden) && !car.visible);
            REQUIRE(!car.update(true,true,false,1060,1060,WheelHud::shown) && !car.visible);
            // A low frame rate spaces the car queries 140-160 ms apart: while the game shows the
            // wheel it stays open, with no fade edge, until the opener is released.
            WheelSession slow;
            REQUIRE(slow.update(true,true,true,2000,2000,WheelHud::shown));
            REQUIRE(slow.update(true,true,true,2150,2150,WheelHud::shown) && slow.visible);
            const auto edge=slow.fade.edge;
            for(uint64_t t=2150;t<3000;t+=150){
                REQUIRE(slow.update(true,true,true,t,t+140,WheelHud::shown) && slow.visible);
                REQUIRE(slow.update(true,true,true,t+150,t+150,WheelHud::shown) && slow.fade.edge==edge);
            }
            REQUIRE(!slow.update(true,true,false,3000,3010,WheelHud::shown));
            REQUIRE(!slow.update(true,true,true,3000,3200,WheelHud::unknown));
            WheelSession sp;
            REQUIRE(sp.update(true,false,false,1100,1110,WheelHud::hidden) && sp.fade.edge==1100);
            REQUIRE(sp.update(true,false,false,1100,1120,WheelHud::shown) && sp.speaker_hud);
            REQUIRE(!sp.update(true,false,false,1100,1300,WheelHud::unknown));
            REQUIRE(sp.visible && !sp.fade.exiting && sp.fade.sample(1300)==1);
            REQUIRE(sp.update(true,false,false,1410,1410,WheelHud::shown));
            REQUIRE(!sp.update(true,false,false,1410,1420,WheelHud::hidden));
            REQUIRE(sp.fade.edge==1420 && sp.fade.exiting && sp.fade.sample(1420)==1);
            REQUIRE(!sp.update(true,false,false,1450,1470,WheelHud::hidden));
            REQUIRE(sp.fade.edge==1420 && sp.fade.sample(1470)<.5f);
            REQUIRE(!sp.update(true,false,false,1510,1520,WheelHud::hidden) && !sp.visible);
            REQUIRE(!sp.update(true,false,false,1510,1530,WheelHud::unknown) && !sp.visible);
            REQUIRE(!sp.update(true,false,false,1510,1540,WheelHud::hidden) && !sp.visible);
            REQUIRE(sp.update(true,false,false,1550,1550,WheelHud::shown) && sp.visible);
            REQUIRE(!sp.update(false,false,false,1550,1570,WheelHud::shown) && !sp.visible);
            std::cout<<"PASS HUD edges: car waits for quick-select, speaker exits on hide; entry, release and input freshness preserved.\n";
        }
        WheelSession gate;
        for(uint64_t t=100;t<500;t+=20)
            REQUIRE(!gate.update(true,true,false,t,t) && !gate.visible);
        REQUIRE(!gate.update(true,true,true,0,500));
        REQUIRE(gate.update(true,true,true,510,510) && !gate.visible);
        REQUIRE(gate.update(true,true,true,600,600) && gate.visible && !gate.fade.sample(600));
        REQUIRE(gate.update(true,true,true,620,620) && gate.fade.sample(620)>0);
        REQUIRE(gate.update(true,true,true,710,710) && gate.fade.sample(710)==1);
        REQUIRE(!gate.update(true,true,false,711,711) && gate.visible);
        REQUIRE(!gate.update(true,true,false,751,751) && gate.fade.sample(751)<1);
        REQUIRE(!gate.update(true,true,false,811,811) && !gate.visible);
        // A speaker can skip queries during the entire details fade. Stale
        // samples keep the display alive but cannot activate any controls.
        REQUIRE(gate.update(true,false,false,900,900) && gate.visible);
        REQUIRE(!gate.update(true,false,false,900,1050) && gate.fade.sample(1050)>.50f);
        REQUIRE(!gate.update(true,false,false,900,1100) && gate.fade.sample(1100)==1);
        for(uint64_t t=1110;t<2760;t+=10){
            const uint64_t seen=900+((t-900)/310)*310;
            REQUIRE(gate.update(true,false,false,seen,t)==(t-seen<80));
            REQUIRE(gate.visible && gate.speaker && gate.fade.sample(t)==1);
        }
        REQUIRE(!gate.update(true,false,false,2450,2849) && gate.visible);
        REQUIRE(!gate.update(true,false,false,2450,2850) && gate.fade.sample(2850)==1);
        REQUIRE(!gate.update(true,false,false,2450,2900) && gate.fade.sample(2900)<.5f);
        REQUIRE(!gate.update(true,false,false,2450,2950) && !gate.visible);
        REQUIRE(gate.update(true,false,false,3000,3000) && gate.visible);
        REQUIRE(!gate.update(true,true,false,3010,3010) && !gate.visible);
        REQUIRE(gate.update(true,true,true,3150,3150));
        REQUIRE(gate.update(true,true,true,3200,3200));
        REQUIRE(!gate.update(false,true,true,3280,3280) && !gate.visible);
        REQUIRE(!gate.update(true,false,false,3400,3300));
        std::cout<<"PASS native audio timing: list 0-100, prompts and details 100-200, exit 0-100 ms; shared clock, car release, speaker gaps, independent input.\n";
        for(bool xbox:{false,true}){
            std::vector<fm::hud::Glyph> icons;
            fm::hud::triggers(xbox,100,200,50,[](const auto&){return fm::hud::Size{20,22};},
                               [&](const auto& icon){icons.push_back(icon);});
            REQUIRE(icons.size()==2 && icons[0].key==(xbox?"LT":"L2") && icons[1].key==(xbox?"RT":"R2"));
            REQUIRE(icons[0].image && icons[1].image);
            REQUIRE(std::string(icons[0].image)==(xbox?"xbox-lt":"ps-lt"));
            REQUIRE(std::string(icons[1].image)==(xbox?"xbox-rt":"ps-rt"));
            REQUIRE(icons[0].x+icons[0].w<=100.01f && icons[1].x==200);
        }
        for(bool vertical:{false,true}){
            fm::OverlayState state;
            std::vector<fm::hud::Box> boxes;
            auto draw=[&](const auto& b){boxes.push_back(b);};
            fm::hud::meter(state,vertical,0,0,vertical?8:100,vertical?100:8,0,1,draw);
            REQUIRE(boxes.size()==4);
            boxes.clear();
            fm::hud::meter(state,vertical,0,0,vertical?8:100,vertical?100:8,.6f,.5f,draw);
            REQUIRE(boxes.size()==5 && boxes[2].a==.5f && boxes[2].b>.65f);
            REQUIRE(std::abs((vertical?boxes[2].h:boxes[2].w)-60.f)<.01f);
            if(vertical)REQUIRE(std::abs(boxes[2].y-40.f)<.01f);
        }
        std::cout<<"PASS wheel HUD: idle car, opener, speaker, native two-stage reveal, concurrent exit, legends, PS/Xbox triggers and meters.\n";
        g_cfg.button_names=1;
        REQUIRE(hint(true,"Seek forward")=="R2" && hint(true,"Seek back")=="L2");
        REQUIRE(hint(false,"Seek forward")=="R2" && hint(false,"Seek back")=="L2");
        g_cfg.button_names=2;
        REQUIRE(hint(true,"Seek forward")=="RT" && hint(true,"Seek back")=="LT");
        REQUIRE(hint(false,"Seek forward")=="RT" && hint(false,"Seek back")=="LT");
        const auto defaults=parse_config(kDefaultIni);
        REQUIRE(defaults.key_scrub_back=='U' && defaults.key_scrub_fwd=='O');
        REQUIRE(Config{}.key_scrub_back=='U' && Config{}.key_scrub_fwd=='O');
        const auto existing=parse_config("key_scrub_fwd=\r\nkey_scrub_back=LEFT\r\n");
        REQUIRE(!existing.key_scrub_fwd && existing.key_scrub_back==VK_LEFT);
        const auto car=controls_list(true,false);
        REQUIRE(std::any_of(car.begin(),car.end(),[](const auto& h){return h.action=="Seek back" && h.keyboard=="U";}));
        REQUIRE(std::any_of(car.begin(),car.end(),[](const auto& h){return h.action=="Seek forward" && h.keyboard=="O";}));
        std::cout<<"PASS keyboard seek: U back / O forward; defaults, reset, legacy and empty overrides, car hints.\n";
        g_cfg.key_scrub_fwd='G';g_cfg.key_scrub_back='H';
        const auto speakerKeys=controls_list(false,true);
        REQUIRE(std::any_of(speakerKeys.begin(),speakerKeys.end(),[](const auto& h){return h.action=="Seek back" && h.keyboard=="H";}));
        REQUIRE(std::any_of(speakerKeys.begin(),speakerKeys.end(),[](const auto& h){return h.action=="Seek forward" && h.keyboard=="G";}));
        {
            using fm::WheelHud;
            WheelSession speaker;
            WheelSeek scrub;
            auto poll=[&](uint64_t t,WheelHud hud,BYTE l,BYTE r,bool f,bool b){
                bool live=speaker.update(true,false,false,1000,t,hud);
                auto stamp=seek_sample(speaker,false,live,false,hud,1000,t);
                return scrub.poll(stamp!=0,stamp,t,l,r,f,b,5);
            };
            REQUIRE(!poll(1000,WheelHud::shown,0,0,false,false));
            REQUIRE(poll(1020,WheelHud::shown,0,255,false,false)==5);
            REQUIRE(poll(1120,WheelHud::shown,255,0,false,false)==-5);
            REQUIRE(poll(1200,WheelHud::shown,0,0,true,false)==1);
            REQUIRE(poll(1250,WheelHud::shown,0,0,false,true)==-1);
            REQUIRE(!poll(1255,WheelHud::hidden,0,255,false,false));
            REQUIRE(!poll(1490,WheelHud::shown,255,0,false,false));
            REQUIRE(!seek_sample(speaker,true,true,false,WheelHud::shown,1500,1501));
            std::cout<<"PASS speaker seek: U/O, rebinds, both trigger families, query gaps, hidden and expired.\n";
        }
        for(const auto& item:controls_list(false))
            REQUIRE(item.action!="Seek forward" && item.action!="Seek back");
        // Driving into the wheel must not seek. Releasing just one trigger
        // re-arms it independently. No modifier button is needed.
        WheelSeek seek;
        g_pad_prev=g_pad_now=0;
        REQUIRE(!seek.poll(false,0,800,0,255,false,false,5));
        REQUIRE(!seek.poll(true,970,1000,0,255,false,false,5));
        REQUIRE(!seek.poll(true,1240,1250,0,255,false,false,5));
        REQUIRE(seek.poll(true,1270,1280,120,255,false,false,5)==-1);
        REQUIRE(!seek.poll(true,1290,1300,0,0,false,false,5));
        REQUIRE(seek.poll(true,1310,1320,0,255,false,false,8)==8);
        REQUIRE(!seek.poll(true,1540,1569,0,255,false,false,8));
        REQUIRE(seek.poll(true,1550,1570,0,200,false,false,8)==1);
        REQUIRE(seek.poll(true,1590,1600,201,0,false,false,8)==-8);
        REQUIRE(!seek.poll(true,1601,1610,255,255,false,false,8));
        REQUIRE(!seek.poll(true,1611,1620,30,30,false,false,8));
        REQUIRE(seek.poll(true,1630,1640,0,31,false,false,8)==1);
        REQUIRE(!seek.poll(true,1645,1650,0,0,false,false,8));
        // Same frame, stale wheel, future timestamp, non-Custom or no
        // wheel: neither the keyboard shortcuts nor the triggers may seek.
        REQUIRE(!seek.poll(true,1645,1660,255,0,false,false,8));
        REQUIRE(!seek.poll(true,1700,1820,0,255,false,false,8));
        REQUIRE(!seek.poll(true,1851,1850,0,0,true,false,8));
        REQUIRE(!seek.poll(false,1870,1880,0,255,true,false,8));
        REQUIRE(!seek.poll(true,0,1900,255,0,false,true,8));
        REQUIRE(!seek.poll(true,1910,1920,0,0,false,false,8));
        REQUIRE(seek.poll(true,1930,1940,0,0,true,false,8)==1);
        REQUIRE(seek.poll(true,1950,1960,0,0,false,true,8)==-1);
        REQUIRE(!seek.poll(false,0,2500,0,0,false,true,8));
        REQUIRE(!seek.poll(true,2510,2520,0,0,false,true,8));
        REQUIRE(!seek.poll(true,2530,2540,0,0,false,false,8));
        REQUIRE(seek.poll(true,2550,2560,255,0,false,false,600)==-20);
        REQUIRE(seek.poll(true,2820,2830,0,255,false,false,20)==20);
        std::cout<<"PASS wheel seek: triggers, driving guard, repeat, closed/stale wheel, keys, prompts, Controls reset.\n";
        g_cfg.pad_wheel_next_track=0;g_pad_now=up;
        REQUIRE(!track_step(false,false,true,970,1000));
        g_pad_now=old_pad;g_pad_prev=old_prev;g_cfg=saved;
        std::cout<<"PASS wheel songs: Up/Down, held opener, single press, closed wheel, HUD, independent rebinding and Advanced reset.\n";
    }
    std::cout<<"PASS Controls split by device, Advanced sections, percentage meters, decimal entry, cache presets, immediate single/tab restore.\n";
    std::cout<<"PASS native radio: "<<expected<<" settings, "<<hidden<<" INI-only, 6 tabs; meters, choices, contextual drafts, pause-only access, tab-scoped reset, disabled prompts, files, links, direct rename, rebinding, HUD layout, PS/Xbox/key icons and fades; Backspace repeat, UTF-8 erase and editor keys\n";
    return check_pause_entry(nullptr);
}
