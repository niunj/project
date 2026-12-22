#include <vsgraysim/procedural_world/Model.h>
int main() {
    using namespace vsgraysim::procedural;
    Hall hall{{0,5,0},26,11,5,0,{5,5,4,5}};
    return envelope(hall).empty()||groundCluster({{0,5,0},.2f,.1f,.6f,Cover::Scree,84}).empty();
}
