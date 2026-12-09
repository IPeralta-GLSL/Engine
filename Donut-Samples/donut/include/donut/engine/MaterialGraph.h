#pragma once

#include <donut/core/math/math.h>
#include <donut/core/json.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace donut::engine
{
    enum class MatNodeType
    {
        Texture = 0,
        Color,
        Float,
        Math,
        Output,
        Split,
        Combine,
        OneMinus,
        Clamp
    };

    struct MatNode
    {
        int id = 0;
        MatNodeType type = MatNodeType::Float;
        float x = 0.f, y = 0.f;
        std::string texture;
        dm::float4 color = dm::float4(1.f, 1.f, 1.f, 1.f);
        float value = 0.5f;
        int op = 0;
        dm::float4 defBaseColor = dm::float4(1.f, 1.f, 1.f, 1.f);
        float defRoughness = 0.5f;
        float defMetalness = 0.f;
        dm::float4 defEmissive = dm::float4(0.f, 0.f, 0.f, 1.f);
    };

    struct MatLink
    {
        int id = 0;
        int fromNode = 0;
        int fromPin = 0;
        int toNode = 0;
        int toPin = 0;
    };

    struct MaterialGraph
    {
        std::string name = "material";
        std::vector<MatNode> nodes;
        std::vector<MatLink> links;
        int nextId = 1;
    };

    struct MatEval
    {
        bool tex = false;
        std::string texture;
        dm::float4 color = dm::float4(1.f, 1.f, 1.f, 1.f);
        float scalar = 0.5f;
    };

    inline const MatNode* FindNode(const MaterialGraph& g, int id)
    {
        for (const auto& n : g.nodes)
            if (n.id == id)
                return &n;
        return nullptr;
    }

    inline MatEval EvalPin(const MaterialGraph& g, int nodeId, int pin, int depth = 0, std::unordered_map<uint64_t, MatEval>* memo = nullptr)
    {
        MatEval r;
        if (depth > 32)
            return r;
        const uint64_t key = uint64_t(uint32_t(nodeId)) * 256 + uint64_t(pin);
        if (memo)
        {
            auto it = memo->find(key);
            if (it != memo->end())
                return it->second;
        }
        const MatNode* n = FindNode(g, nodeId);
        if (!n)
            return r;
        auto input = [&](int inPin) -> MatEval
        {
            for (const auto& l : g.links)
                if (l.toNode == nodeId && l.toPin == inPin)
                    return EvalPin(g, l.fromNode, l.fromPin, depth + 1, memo);
            MatEval d;
            d.scalar = 0.f;
            d.color = dm::float4(0.f, 0.f, 0.f, 1.f);
            return d;
        };
        switch (n->type)
        {
        case MatNodeType::Texture:
            if (pin == 0) { r.tex = true; r.texture = n->texture; r.color = dm::float4(1.f); }
            else r.scalar = 1.f;
            break;
        case MatNodeType::Color:
            r.color = n->color;
            r.scalar = (n->color.x + n->color.y + n->color.z) / 3.f;
            break;
        case MatNodeType::Float:
            r.scalar = n->value;
            r.color = dm::float4(n->value, n->value, n->value, 1.f);
            break;
        case MatNodeType::Math:
        {
            const MatEval a = input(0);
            const MatEval b = input(1);
            if (n->op == 0) { r.color = a.color + b.color; r.scalar = a.scalar + b.scalar; }
            else if (n->op == 1) { r.color = a.color * b.color; r.scalar = a.scalar * b.scalar; }
            else if (n->op == 2) { const float t = b.scalar; r.color = a.color * (1.f - t) + b.color * t; r.scalar = a.scalar * (1.f - t) + b.scalar * t; }
            else { r.scalar = std::pow(std::max(0.f, a.scalar), b.scalar); r.color = dm::float4(r.scalar, r.scalar, r.scalar, 1.f); }
            break;
        }
        case MatNodeType::Split:
        {
            const MatEval a = input(0);
            if (pin == 0) r.scalar = a.color.x;
            else if (pin == 1) r.scalar = a.color.y;
            else r.scalar = a.color.z;
            r.color = dm::float4(r.scalar, r.scalar, r.scalar, 1.f);
            break;
        }
        case MatNodeType::Combine:
        {
            const MatEval a = input(0), b = input(1), c = input(2);
            r.color = dm::float4(a.scalar, b.scalar, c.scalar, 1.f);
            r.scalar = (a.scalar + b.scalar + c.scalar) / 3.f;
            break;
        }
        case MatNodeType::OneMinus:
        {
            const MatEval a = input(0);
            r.scalar = 1.f - a.scalar;
            r.color = dm::float4(1.f - a.color.x, 1.f - a.color.y, 1.f - a.color.z, 1.f);
            break;
        }
        case MatNodeType::Clamp:
        {
            const MatEval a = input(0);
            r.scalar = std::min(1.f, std::max(0.f, a.scalar));
            r.color = dm::float4(std::min(1.f, std::max(0.f, a.color.x)), std::min(1.f, std::max(0.f, a.color.y)), std::min(1.f, std::max(0.f, a.color.z)), 1.f);
            break;
        }
        default:
            break;
        }
        if (memo)
            (*memo)[key] = r;
        return r;
    }

    struct MatPBR
    {
        MatEval baseColor;
        float roughness = 0.5f;
        float metalness = 0.f;
        MatEval normal;
        MatEval emissive;
    };

    inline MatPBR EvaluatePBR(const MaterialGraph& g)
    {
        MatPBR p;
        std::unordered_map<uint64_t, MatEval> memo;
        p.baseColor.color = dm::float4(1.f);
        for (const auto& n : g.nodes)
        {
            if (n.type != MatNodeType::Output)
                continue;
            p.baseColor.color = n.defBaseColor;
            p.roughness = n.defRoughness;
            p.metalness = n.defMetalness;
            p.emissive.color = n.defEmissive;
            for (const auto& l : g.links)
            {
                if (l.toNode != n.id)
                    continue;
                const MatEval e = EvalPin(g, l.fromNode, l.fromPin, 0, &memo);
                if (l.toPin == 0) p.baseColor = e;
                else if (l.toPin == 1) p.roughness = e.scalar;
                else if (l.toPin == 2) p.metalness = e.scalar;
                else if (l.toPin == 3) p.normal = e;
                else if (l.toPin == 4) p.emissive = e;
            }
        }
        return p;
    }

    inline Json::Value SaveGraph(const MaterialGraph& g)
    {
        Json::Value root(Json::objectValue);
        root["name"] = g.name;
        root["nextId"] = g.nextId;
        Json::Value nodes(Json::arrayValue);
        for (const auto& n : g.nodes)
        {
            Json::Value j(Json::objectValue);
            j["id"] = n.id;
            j["type"] = int(n.type);
            j["x"] = n.x;
            j["y"] = n.y;
            j["texture"] = n.texture;
            Json::Value c(Json::arrayValue);
            c.append(n.color.x); c.append(n.color.y); c.append(n.color.z); c.append(n.color.w);
            j["color"] = c;
            j["value"] = n.value;
            j["op"] = n.op;
            Json::Value dc(Json::arrayValue);
            dc.append(n.defBaseColor.x); dc.append(n.defBaseColor.y); dc.append(n.defBaseColor.z); dc.append(n.defBaseColor.w);
            j["defBaseColor"] = dc;
            j["defRoughness"] = n.defRoughness;
            j["defMetalness"] = n.defMetalness;
            Json::Value de(Json::arrayValue);
            de.append(n.defEmissive.x); de.append(n.defEmissive.y); de.append(n.defEmissive.z); de.append(n.defEmissive.w);
            j["defEmissive"] = de;
            nodes.append(j);
        }
        root["nodes"] = nodes;
        Json::Value links(Json::arrayValue);
        for (const auto& l : g.links)
        {
            Json::Value j(Json::objectValue);
            j["id"] = l.id;
            j["fromNode"] = l.fromNode;
            j["fromPin"] = l.fromPin;
            j["toNode"] = l.toNode;
            j["toPin"] = l.toPin;
            links.append(j);
        }
        root["links"] = links;
        return root;
    }

    inline MaterialGraph LoadGraph(const Json::Value& root)
    {
        MaterialGraph g;
        g.name = root.get("name", "material").asString();
        g.nextId = root.get("nextId", 1).asInt();
        if (g.nextId < 1) g.nextId = 1;
        for (const auto& j : root["nodes"])
        {
            MatNode n;
            n.id = j.get("id", 0).asInt();
            n.type = MatNodeType(j.get("type", 0).asInt());
            n.x = j.get("x", 0.f).asFloat();
            n.y = j.get("y", 0.f).asFloat();
            n.texture = j.get("texture", "").asString();
            const Json::Value& c = j["color"];
            if (c.isArray() && c.size() >= 4)
                n.color = dm::float4(c[0].asFloat(), c[1].asFloat(), c[2].asFloat(), c[3].asFloat());
            n.value = j.get("value", 0.5f).asFloat();
            n.op = j.get("op", 0).asInt();
            const Json::Value& dc = j["defBaseColor"];
            if (dc.isArray() && dc.size() >= 4)
                n.defBaseColor = dm::float4(dc[0].asFloat(), dc[1].asFloat(), dc[2].asFloat(), dc[3].asFloat());
            n.defRoughness = j.get("defRoughness", 0.5f).asFloat();
            n.defMetalness = j.get("defMetalness", 0.f).asFloat();
            const Json::Value& de = j["defEmissive"];
            if (de.isArray() && de.size() >= 4)
                n.defEmissive = dm::float4(de[0].asFloat(), de[1].asFloat(), de[2].asFloat(), de[3].asFloat());
            g.nodes.push_back(n);
            g.nextId = std::max(g.nextId, n.id + 1);
        }
        for (const auto& j : root["links"])
        {
            MatLink l;
            l.id = j.get("id", 0).asInt();
            l.fromNode = j.get("fromNode", 0).asInt();
            l.fromPin = j.get("fromPin", 0).asInt();
            l.toNode = j.get("toNode", 0).asInt();
            l.toPin = j.get("toPin", 0).asInt();
            g.links.push_back(l);
            g.nextId = std::max(g.nextId, l.id + 1);
        }
        return g;
    }
}
