#pragma once
#include "engine.hpp"
#include <SFML/Graphics.hpp>
#include <array>
#include <cmath>

namespace RouteOverlay {
inline sf::Color alpha(sf::Color color, sf::Uint8 value) {
    color.a=value;
    return color;
}

inline sf::Uint8 routeAlpha(int robotId,int selectedRobot) {
    if(selectedRobot==0) return 125;
    return robotId==selectedRobot ? 235 : 28;
}

inline void segment(sf::RenderTarget& canvas,sf::Vector2f from,sf::Vector2f to,
                    sf::Color color,float thickness) {
    const float dx=to.x-from.x,dy=to.y-from.y;
    const float length=std::sqrt(dx*dx+dy*dy);
    if(length<.1f) return;
    sf::RectangleShape line({length,thickness});
    line.setOrigin(0,thickness/2.f); line.setPosition(from);
    line.setRotation(std::atan2(dy,dx)*180.f/3.14159265f);
    line.setFillColor(color); canvas.draw(line);
}

inline void drawRoute(sf::RenderTarget& canvas,const std::vector<Position>& route,int robotId,
                      int selectedRobot,float ox,float oy,float cell,sf::Color color) {
    if(route.size()<2) return;
    const bool focused=selectedRobot==robotId;
    const sf::Uint8 opacity=routeAlpha(robotId,selectedRobot);
    auto center=[&](Position p){ return sf::Vector2f(ox+(p.x+.5f)*cell,oy+(p.y+.5f)*cell); };
    const float width=focused?3.5f:2.f;
    for(std::size_t i=1;i<route.size();++i) {
        const auto from=center(route[i-1]),to=center(route[i]);
        segment(canvas,from,to,alpha(sf::Color(9,22,29),sf::Uint8(opacity/2)),width+3.f);
        segment(canvas,from,to,alpha(color,opacity),width);
        if(focused && i%4==0) {
            sf::CircleShape dot(2.5f,16); dot.setOrigin(2.5f,2.5f); dot.setPosition(to);
            dot.setFillColor(alpha(color,opacity)); canvas.draw(dot);
        }
    }
    const auto destination=center(route.back());
    sf::CircleShape marker(focused?7.f:5.f,24);
    marker.setOrigin(marker.getRadius(),marker.getRadius()); marker.setPosition(destination);
    marker.setFillColor(alpha(sf::Color(24,39,50),focused?210:110));
    marker.setOutlineThickness(focused?2.f:1.f); marker.setOutlineColor(alpha(color,opacity));
    canvas.draw(marker);
}

inline void draw(sf::RenderTarget& canvas,const std::vector<std::vector<Position>>& routes,
                 int selectedRobot,float ox,float oy,float cell,
                 const std::array<sf::Color,4>& colors) {
    for(std::size_t i=0;i<routes.size() && i<colors.size();++i)
        if(selectedRobot==0 || selectedRobot!=int(i)+1)
            drawRoute(canvas,routes[i],int(i)+1,selectedRobot,ox,oy,cell,colors[i]);
    if(selectedRobot>0 && selectedRobot<=int(routes.size()) && selectedRobot<=int(colors.size()))
        drawRoute(canvas,routes[selectedRobot-1],selectedRobot,selectedRobot,ox,oy,cell,colors[selectedRobot-1]);
}

inline void selfTest() {
    require(routeAlpha(2,0)==125,"all-route opacity incorrect");
    require(routeAlpha(2,2)==235,"selected route was not emphasized");
    require(routeAlpha(1,2)==28,"unselected route was not faded");
}
}
