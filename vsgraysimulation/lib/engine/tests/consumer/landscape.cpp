#include <vsgraysim/nature/Landscape.h>
int main() {
    vsgraysim::nature::Landscape l;
    vsgraysim::nature::Edits changes;
    changes.ground={{1,{{-100,-50},{20,200}},"basalt",.3f,true}};
    l.commit(l.preview(l.snapshot(),changes));
    return l.snapshot().sample({5,5}).ground==1?0:1;
}
