#pragma once

#include "overlay.hpp"
#include "menu_theme.hpp"
#include "menu_prompts.hpp"
#include <algorithm>
#include <cmath>

// The bridge and layered-window fallback use the same safe area, font roles
// and measurements. All positions inside a card are relative to its top left.
namespace fm::hud {
enum Face { body, title, heading, button };
// Change the displayed text only. Never case-fold input names, paths or
// stored metadata, and leave UTF-8 multibyte characters untouched.
inline std::string caption(std::string s){
    for(char& c:s)if(c>='a' && c<='z')c=char(c-'a'+'A');
    return s;
}
struct Size { float w,h; };
struct Label { Face face; std::string text; float x,y,width,height,shade; };
struct Box { float x,y,w,h,r,g,b,a,radius; };
struct Glyph {
    std::string key;
    const char* image;
    bool keyboard;
    float x,y,w,h,tw,th;
};
// The same theme lookup, font metrics and fallback shape serve the legend
// and time display. Never substitute a bumper image for a trigger.
inline Glyph prompt(bool keyboard,bool xbox,std::string key,Size text,float size){
    const auto face=keyboard?menu::Face::prompt_key:
        (xbox?menu::Face::prompt_xbox:menu::Face::prompt_ps);
    const auto file=menu::prompt_file(face,key);
    const float width=file && !keyboard?size:std::max(size,text.w+.64f*text.h);
    return {std::move(key),file,keyboard,0,0,width,size,text.w,text.h};
}
template<class Measure,class Draw>
void triggers(bool xbox,float left,float right,float cy,Measure measure,Draw draw){
    for(bool forward:{false,true}){
        const std::string key=xbox?(forward?"RT":"LT"):(forward?"R2":"L2");
        const auto text=measure(key);
        auto g=prompt(false,xbox,key,text,text.h*1.52f);
        g.x=forward?right:left-g.w;
        g.y=cy-g.h*.5f;
        draw(g);
    }
}

// Draw a bordered track with an outlined playhead. Volume uses the same
// geometry rotated counterclockwise; both ends are exact (no minimum fill).
template<class Draw>
void meter(const OverlayState& s,bool vertical,float x,float y,float w,float h,float value,float fade,Draw draw){
    if(w<=0 || h<=0 || fade<=0)return;
    const float length=vertical?h:w, thickness=vertical?w:h;
    const float rim=std::max(1.f,std::round(thickness*.15f));
    const float pos=length*std::clamp(value,0.f,1.f);
    const uint8_t ink[]={22,20,32,242};
    auto bar=[&](float start,float end,float extra,const uint8_t* color){
        if(end<=start)return;
        const float a=extra*2+thickness;
        draw(Box{vertical?x-extra:x+start, vertical?y+h-end:y-extra,
                 vertical?a:end-start, vertical?end-start:a,
                 color[0]/255.f,color[1]/255.f,color[2]/255.f,fade*color[3]/255.f,0});
    };
    bar(-rim,length+rim,rim,ink);
    bar(0,length,0,s.back);
    bar(0,pos,0,s.fill);
    bar(pos-2.5f*rim,pos+2.5f*rim,3*rim,ink);
    bar(pos-1.5f*rim,pos+1.5f*rim,2*rim,s.fill);
}
struct Card {
    float x=0,y=0,w=0,h=0;
    float art_x=0,art_y=0,art_s=0;   // the song's picture (art_s = 0: none)
    std::vector<Label> labels;
    std::vector<Glyph> glyphs;
    std::vector<Box> boxes;
    void label(const Label& t,float left,float center){
        auto& l=labels.emplace_back(t);
        l.x=left;l.y=center-t.height*.5f;
    }
    void panel(const Label& caption,float pad,float line){
        boxes.push_back({0,0,w,h,.09f,.085f,.145f,.86f,0});
        label(caption,pad,pad*.78f+caption.height*.5f);
        boxes.push_back({pad,pad*1.18f+caption.height,w-2*pad,line,1.f,.53f,.71f,.98f,0});
    }
};
struct Cards { Card controls,track; };

// Some user mappings (including punctuation, Pause and triggers) have no
// installed sprite. Give each its own shaped cap instead of a text chord.
template<class Rect,class Text>
void keycap(const Glyph& g,Rect rect,Text text){
    const float rim=std::max(1.f,g.h*.065f);
    const bool trigger=!g.keyboard && (g.key=="L2" || g.key=="R2" || g.key=="LT" || g.key=="RT");
    const bool face=!g.keyboard && (g.key=="Square" || g.key=="Cross" || g.key=="Circle" ||
        g.key=="Triangle" || g.key=="A" || g.key=="B" || g.key=="X" || g.key=="Y");
    const float round=g.h*(face?.5f:trigger?.14f:g.keyboard?.15f:.36f);
    const float h=face?g.h:g.h*.86f, y=g.y+(g.h-h)*.5f;
    if(trigger){
        // Short shoulder above the key face, mirrored on the right trigger.
        const float left=g.x+g.w*(g.key[0]=='L'?.08f:.26f);
        rect(left,g.y,g.w*.66f,h*.45f,.06f,round);
    }
    rect(g.x,y,g.w,h,.06f,round);
    rect(g.x+rim,y+rim,g.w-2*rim,h-2*rim,.98f,round*.8f);
    // Resolution-independent button marks. These use only the same rounded
    // primitives already supported by both renderers; no external sprites.
    if(!g.keyboard){
        const float cx=g.x+g.w*.5f,cy=y+h*.5f;
        auto box=[&](float x,float y,float w,float height,float shade,float radius){
            rect(cx+(x-w*.5f)*h,cy+(y-height*.5f)*h,w*h,height*h,shade,radius*h);
        };
        auto stroke=[&](float x,float y,float u,float v){
            const int n=std::clamp(int(h*.65f),12,48);
            for(int i=0;i<=n;++i){
                const float t=float(i)/n;
                box(x+(u-x)*t,y+(v-y)*t,.084f,.084f,.08f,.042f);
            }
        };
        if(g.key=="Circle" || g.key=="Square"){
            const float r=g.key=="Circle"?.30f:.018f;
            box(0,0,.58f,.58f,.08f,r);
            box(0,0,.41f,.41f,.98f,r);
            return;
        }
        if(g.key=="Cross"){
            stroke(-.2f,-.2f,.2f,.2f);stroke(.2f,-.2f,-.2f,.2f);return;
        }
        if(g.key=="Triangle"){
            stroke(0,-.26f,.26f,.19f);stroke(0,-.26f,-.26f,.19f);
            box(0,.19f,.58f,.084f,.08f,.04f);return;
        }
        if(g.key.starts_with("D-pad")){
            box(0,0,.68f,.21f,.61f,.035f);box(0,0,.21f,.68f,.61f,.035f);
            const int dx=int(g.key=="D-pad Right")-int(g.key=="D-pad Left");
            const int dy=int(g.key=="D-pad Down")-int(g.key=="D-pad Up");
            box(dx*.218f,dy*.218f,.23f,.23f,.05f,.035f);return;
        }
        if(g.key=="Options" || g.key=="Menu"){
            for(int i=-1;i<=1;++i)box(0,i*.16f,.54f,.075f,.08f,.03f);
            return;
        }
        if(g.key=="View"){
            for(int i:{-1,1}){
                box(i*.10f,i*.08f,.40f,.34f,.08f,.03f);
                box(i*.10f,i*.08f,.27f,.21f,.98f,.02f);
            }
            return;
        }
    }
    text(g.x+(g.w-g.tw)*.5f,g.y+(g.h-g.th)*.5f,g.key);
}

// Original type size and margins. Never scale both panels down just because
// the user might have a large minimap.
inline int card_px(float, float h){
    return std::max(12,int(std::lround(.0200f*h)));
}

struct Bounds {
    float x,y,w,h;
    bool intersects(float left,float top,float width,float height) const {
        return w>0 && h>0 && left<x+w && left+width>x && top<y+h && top+height>y;
    }
};

// Convert the individual HUD footprints to this renderer's viewport.
// The expanded radar is 832 x 464. The 604-wide transport feed above it
// is independent of the right-hand vehicle stats in the wheel.
struct Obstacles {
    Bounds map{},directions{},nameplate{},vehicle{};
    Obstacles(const CornerHud& hud,float sw,float sh){
        const float px=std::min(sw/3840.f,sh/2160.f);
        const float inset=std::max(0.f,(sw-3840.f*px)*.5f);
        const float radar=px*std::clamp(hud.scale,.5f,1.5f);
        const float left=(hud.edges?0.f:inset)+64.f*radar;
        float top=sh-56.f*radar;
        if(hud.radar_space()){
            top-=464.f*radar;
            map={left,top,832.f*radar,464.f*radar};
        }
        if(hud.gps==WheelHud::shown){
            top-=248.f*px;
            directions={left,top,1066.f*px,248.f*px};
        }
        if(hud.name_space())
            nameplate={left,top-248.f*px,604.f*px,232.f*px};
        if(hud.stats_space())
            vehicle={sw-inset-928.f*px,sh-400.f*px,864.f*px,344.f*px};
    }
    float lift(float left,float top,float width,float height,float gap) const {
        // Bottom to top: clearing the map can put the card into the GPS row.
        for(const auto& box:{map,directions,nameplate,vehicle}){
            if(box.intersects(left,top,width,height))
                top=box.y-height-gap;
        }
        return top;
    }
};

template<class Measure>
Cards layout(const OverlayState& s,float sw,float sh,bool controls,bool playing,Measure measure){
    Cards out;
    if(!controls && !playing)return out;
    auto fit=[&](Face face,std::string text,float limit,float shade=1.f){
        auto size=measure(face,text);
        if(size.w>limit){
            // Only cut at UTF-8 boundaries, even for long filenames and pasted metadata.
            size_t a=0,b=text.size();
            while(a<b){
                auto end=(a+b+1)/2;
                while(end>0 && end<text.size() && (text[end]&0xc0)==0x80)--end;
                if(end<=a){b=(a+b+1)/2-1;continue;}
                if(measure(face,text.substr(0,end)+"...").w<=limit)a=end;
                else b=end-1;
            }
            text.resize(a);
            text+="...";
            size=measure(face,text);
        }
        return Label{face,std::move(text),0,0,size.w,size.h,shade};
    };
    const float em=std::max(1.f,measure(button,"Ag").h);
    const float pad=em*.75f, gap=em*.9f, line=std::max(1.f,std::round(sh/720.f));
    const float safe=sw*.0165f;
    const float bottom=.955f*sh, clearance=std::max(2.f,std::round(.006f*sh));
    const Obstacles obstacles(s.corners,sw,sh);
    const float column=sw*.315f;
    auto& c=out.controls;
    if(controls && !s.controls.empty()){
        const auto head=fit(heading,s.controls_title,column-2*pad);
        const float top=head.height+pad*1.55f, endPad=pad*.55f;
        float row=em*1.78f;
        const float size=em*1.52f;
        float left=0,right=0;
        struct Line { Label action; float width=0; std::vector<Glyph> icons; std::vector<Label> joins; };
        std::vector<Line> lines;
        for(const auto& hint:s.controls){
            Line line{};
            auto join=[&](const char* t){
                auto op=fit(body,t,em,.78f);
                op.x=line.width+em*.12f;
                line.width=op.x+op.width+em*.12f;
                line.joins.push_back(std::move(op));
            };
            auto glyph=[&](bool keyboard,std::string key){
                auto t=measure(button,key=="PAUSE"?"Pause":key);
                auto g=prompt(keyboard,s.xbox_names,std::move(key),t,size);
                if(g.key=="PAUSE")g.key="Pause";
                g.x=line.width;
                line.width+=g.w;
                line.icons.push_back(std::move(g));
            };
            if(!hint.keyboard.empty())glyph(true,hint.keyboard);
            if(!hint.buttons.empty()){
                if(!line.icons.empty())join("/");
                // Split only the formatted controller chord, never a keyboard "+".
                for(size_t i=0;i<hint.buttons.size();){
                    const auto plus=hint.buttons.find(" + ",i), alt=hint.buttons.find(" / ",i);
                    const auto j=std::min(plus,alt);
                    glyph(false,hint.buttons.substr(i,j-i));
                    if(j==std::string::npos)break;
                    join(j==plus?"+":"/");i=j+3;
                }
            }
            right=std::max(right,line.width);
            lines.push_back(std::move(line));
        }
        const float textLimit=std::min(sw*.18f,std::max(2*em,column-2*pad-gap-right));
        for(size_t i=0;i<lines.size();++i){
            lines[i].action=fit(body,caption(s.controls[i].action),textLimit,.94f);
            left=std::max(left,lines[i].action.width);
        }
        c.w=std::ceil(2*pad+std::max(head.width,left+gap+right));
        c.h=std::ceil(top+row*lines.size()+endPad);
        c.x=safe;c.y=obstacles.lift(safe,bottom-c.h,c.w,c.h,clearance);
        if(c.y<0){
            // Only when a real collision would push the header off screen,
            // collapse row whitespace, keeping the same type and width.
            const float available=std::floor(c.y+c.h);
            row=std::min(row,(available-top-endPad)/float(lines.size()));
            c.h=available;
            c.y=0;
        }
        c.panel(head,pad,line);
        float y=top;
        for(auto& group:lines){
            if(y>top)c.boxes.push_back({pad,y,c.w-2*pad,1,1,1,1,.15f,0});
            const float mid=y+.5f*row,x=c.w-pad-group.width;
            c.label(group.action,pad,mid);
            for(auto& g:group.icons){
                if(g.h>row){
                    const float actual=row-1;
                    if(g.image){g.x+=(g.w-actual)*.5f;g.w=actual;}
                    g.h=actual;
                }
                g.x+=x;g.y=mid-g.h*.5f;
                c.glyphs.push_back(std::move(g));
            }
            for(auto& t:group.joins)c.label(t,x+t.x,mid);
            y+=row;
        }
    }
    if(playing){
        auto& n=out.track;
        const float nx=std::isfinite(s.np_x)?s.np_x:.0165f;
        const float ny=std::isfinite(s.np_y)?s.np_y:.695f;
        // Preserve the full-size card. Only shorten unusually long labels
        // that would extend into the active wheel's centre column.
        const float limit=c.h && nx<.30f && !s.np_corner ? std::max(em,sw*(.333f-std::max(nx,0.f))-2*pad) : sw*.36f;
        // The song's picture: a square left of the song lines, as tall as both of them.
        const bool art=!s.np_art.empty();
        const float guess=art?std::round(em*2.6f):0;
        auto head=fit(heading,"NOW PLAYING",limit);
        auto song=fit(title,caption(s.np_title),art?std::max(em,limit-guess-pad*.6f):limit);
        auto artist=fit(body,caption(s.np_artist),art?std::max(em,limit-guess-pad*.6f):limit,.83f);
        const float top=head.height+pad*1.65f;
        const float block=song.height+(artist.text.empty()?0:artist.height+.13f*em);
        const float side=art?std::round(std::max(block,guess)):0;
        const float tx=pad+(art?side+pad*.6f:0);
        const float ty=top+(art?(side-block)*.5f:0);
        n.w=std::ceil(std::max({sw*.19f,2*pad+head.width,tx+pad+std::max(song.width,artist.width)}));
        n.h=std::ceil(top+std::max(block,side)+pad*.8f);
        if(art){n.art_x=pad;n.art_y=top;n.art_s=side;}
        n.x=std::clamp(sw*nx,0.f,std::max(0.f,sw-n.w));
        const float preferred=std::clamp(sh*ny-n.h,0.f,std::max(0.f,sh-n.h));
        n.y=obstacles.lift(n.x,preferred,n.w,n.h,clearance);
        if(s.np_corner){   // the pause menu: lower right, clear of everything (no radar or wheel there)
            n.x=std::max(0.f,sw*(1-.0165f)-n.w);
            n.y=std::max(0.f,sh*.93f-n.h);
        }
        const Bounds legend{c.x,c.y,c.w,c.h};
        if(legend.intersects(n.x,n.y,n.w,n.h))
            n.y=obstacles.lift(n.x,c.y-pad-n.h,n.w,n.h,clearance);
        if(n.y<0){
            // No vertical slot (e.g. max radar + eleven bindings). Keep
            // the type size and avoid clipping either panel off the screen.
            n.x=std::min(sw-n.w,pad+std::max({c.x+c.w,obstacles.map.x+obstacles.map.w,
                                            obstacles.directions.x+obstacles.directions.w,
                                            obstacles.nameplate.x+obstacles.nameplate.w}));
            n.y=std::max(sh*.48f,std::min(preferred,sh-n.h));
        }
        n.panel(head,pad,line);
        n.label(song,tx,ty+song.height*.5f);
        if(!artist.text.empty())n.label(artist,tx,ty+song.height+.13f*em+artist.height*.5f);
    }
    return out;
}
} // namespace fm::hud
