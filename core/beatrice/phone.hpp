#pragma once
#include "phone_layers.hpp"
struct PhoneEngine {
    std::vector<Conv> cs;
    Norm proj;
    beatrice::Causal embed;
    Norm en;
    std::vector<Block> blocks;
    Norm fin;
    Linear head;
    V convA, convB;
    static std::vector<Conv> convs(std::istream &f) {
        std::vector<Conv> cs;
        int ch[] = {1, 16, 32, 64, 128, 128, 128}, ks[] = {10, 3, 3, 3, 3, 2},
            ss[] = {5, 2, 2, 2, 2, 2};
        for (int i = 0; i < 6; i++)
            cs.emplace_back(f, ch[i], ch[i + 1], ks[i], ss[i]);
        return cs;
    }
    static std::vector<Block> bs(std::istream &f) {
        std::vector<Block> b;
        for (int i = 0; i < 20; i++)
            b.emplace_back(f);
        return b;
    }
    PhoneEngine(std::istream &f)
        : cs(convs(f)), proj(f), embed(causal(f, 9, 1)), en(f), blocks(bs(f)), fin(f),
          head(f, 128, 128) {}
    V run(V x) {
        cs.front().runInto(x, convA);
        for (size_t i = 1; i < cs.size(); ++i) {
            cs[i].runInto(convA, convB);
            convA.swap(convB);
        }
        proj.inplace(convA);
        V a(128);
        embed.push(convA.data(), a.data());
        x = a;
        en.inplace(x);
        for (auto &b : blocks)
            b.run(x);
        fin.inplace(x);
        for (auto &v : x)
            v = gelu(v);
        return head.run(x);
    }
};
