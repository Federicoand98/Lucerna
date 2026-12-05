// ---- I volumi (ADR 0028) ------------------------------------------------------
// Un Mezzo sta nel materiale di un oggetto chiuso: estinzione scalare (VolumeDensity), albedo a
// colori (VolumeColor), fase di Henyey-Greenstein. L'interno del vetro e' un mezzo che assorbe
// soltanto: RefractionColor e' il colore trasmesso a distanza 1, quindi l'assorbimento per canale
// e' -log(RefractionColor), esatto e senza campionamento.

// I mezzi in cui il raggio e' entrato, il piu' recente in cima. Un mezzo e' l'indice del materiale
// che lo descrive (>= 0) o un'istanza VDB v, scritta -2 - v; -1 = nessuno. Oltre MEDIUM_STACK
// livelli si perde il piu' esterno.
const int MEDIUM_STACK = 4;
struct MediumStack {
    int Medium[MEDIUM_STACK];
    int Count;
};

MediumStack EmptyMedia() {
    MediumStack s;
    s.Count = 0;
    for(int i = 0; i < MEDIUM_STACK; i++)
        s.Medium[i] = -1;
    return s;
}

int TopMedium(MediumStack s) {
    return s.Count > 0 ? s.Medium[s.Count - 1] : -1;
}

void PushMedium(inout MediumStack s, int medium) {
    if(s.Count == MEDIUM_STACK) {
        for(int i = 0; i + 1 < MEDIUM_STACK; i++)
            s.Medium[i] = s.Medium[i + 1];
        s.Count--;
    }
    s.Medium[s.Count] = medium;
    s.Count++;
}

// Esce dal mezzo: toglie il suo ingresso piu' recente. Uscire da uno in cui non si era entrati
// (la camera dentro un oggetto, una mesh aperta) non cambia niente.
void PopMedium(inout MediumStack s, int medium) {
    for(int i = s.Count - 1; i >= 0; i--) {
        if(s.Medium[i] != medium)
            continue;
        for(int j = i; j + 1 < s.Count; j++)
            s.Medium[j] = s.Medium[j + 1];
        s.Count--;
        return;
    }
}

int MediumOf(HitInfo hit) {
    return hit.ObjectType == OBJECT_VOLUME ? -2 - hit.ObjectIndex : hit.MaterialIndex;
}

// Attraversare la superficie di un oggetto con un mezzo: dentro se ci si arriva da fuori
void CrossMediumAt(inout MediumStack s, bool inside, int medium) {
    if(inside)
        PopMedium(s, medium);
    else
        PushMedium(s, medium);
}

void CrossMedium(inout MediumStack s, HitInfo hit) {
    CrossMediumAt(s, hit.Inside, MediumOf(hit));
}

// Il materiale di un mezzo: il suo, o quello dell'istanza VDB
Material MediumMaterial(int medium) {
    return Materials[clamp(medium >= 0 ? medium : int(Volumes[-2 - medium].Material), 0, numMaterials - 1)];
}

// La densita' di una griglia VDB nel punto del mondo p, interpolata fra gli 8 voxel attorno
float GridDensity(int v, vec3 p) {
    Volume vol = Volumes[v];
    if(vol.GridOffset == 0xFFFFFFFFu)
        return 0.0;
    pnanovdb_buf_t buf;
    buf.unused = 0u;
    pnanovdb_grid_handle_t grid;
    grid.address.byte_offset = vol.GridOffset;
    pnanovdb_root_handle_t root = pnanovdb_tree_get_root(buf, pnanovdb_grid_get_tree(buf, grid));
    pnanovdb_readaccessor_t acc;
    pnanovdb_readaccessor_init(acc, root);
    vec3 index = pnanovdb_grid_world_to_indexf(buf, grid, (vol.InvTransform * vec4(p, 1.0)).xyz);
    vec3 base = floor(index);
    vec3 f = index - base;
    ivec3 b = ivec3(base);
    float c[8];
    for(int k = 0; k < 8; k++) {
        ivec3 ijk = b + ivec3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        c[k] = pnanovdb_read_float(buf, pnanovdb_readaccessor_get_value_address(PNANOVDB_GRID_TYPE_FLOAT, buf, acc, ijk));
    }
    float x00 = mix(c[0], c[1], f.x), x10 = mix(c[2], c[3], f.x), x01 = mix(c[4], c[5], f.x), x11 = mix(c[6], c[7], f.x);
    return max(mix(mix(x00, x10, f.y), mix(x01, x11, f.y), f.z), 0.0);
}

// I mezzi che contengono la camera: un raggio di sonda verso l'alto attraversa tutto, e ogni
// superficie di un mezzo da cui esce senza esserci entrato e' un mezzo in cui la camera sta.
// Si incontrano dal piu' interno al piu' esterno, la pila li vuole al contrario. Il vetro non
// conta: una camera dentro un vetro e' un caso che non serve.
MediumStack CameraMedia(vec3 origin) {
    MediumStack media = EmptyMedia();
    if(hasVolumes == 0)
        return media;
    MediumStack entered = EmptyMedia();
    int found[MEDIUM_STACK];
    int count = 0;
    Ray probe = Ray(origin, normalize(vec3(0.0123, 1.0, 0.0371)), 0.0);
    for(int k = 0; k < 16; k++) {
        BoundaryHit hit = TraceBoundary(probe, 100000.0);
        if(hit.T < 0.0)
            break;
        if(hit.Boundary || (hit.Medium >= 0 && Materials[hit.Medium].VolumeDensity > 0.0)) {
            if(!hit.Inside)
                PushMedium(entered, hit.Medium);
            else {
                int before = entered.Count;
                PopMedium(entered, hit.Medium);
                if(entered.Count == before && count < MEDIUM_STACK)
                    found[count++] = hit.Medium;
            }
        }
        probe.Origin += probe.Direction * (hit.T + 1e-3);
    }
    for(int j = count - 1; j >= 0; j--)
        PushMedium(media, found[j]);
    return media;
}

// L'assorbimento a colori del vetro, per unita' di distanza
vec3 MediumAbsorption(Material m) {
    return m.RefractionProbability > 0.0 ? -log(clamp(m.RefractionColor.rgb, vec3(1e-3), vec3(1.0))) : vec3(0.0);
}

// L'estinzione nel punto: uniforme, modulata dal rumore del materiale o letta dalla griglia
float MediumDensity(int medium, Material m, vec3 p) {
    if(medium < 0)
        return m.VolumeDensity * GridDensity(-2 - medium, p);
    return m.VolumeNoise > 0.5 ? m.VolumeDensity * NoiseValue(m, p) : m.VolumeDensity;
}

// Il maggiorante del delta tracking: la densita' massima. NoiseValue sta in [0, 1]; una griglia
// arriva al suo MaxValue.
float MediumMajorant(int medium, Material m) {
    return medium < 0 ? m.VolumeDensity * Volumes[-2 - medium].MaxValue : m.VolumeDensity;
}

bool Heterogeneous(int medium, Material m) {
    return medium < 0 || m.VolumeNoise > 0.5;
}

// Henyey-Greenstein sull'angolo fra la direzione di arrivo e quella di uscita: g > 0 in avanti
float PhaseHG(float cosTheta, float g) {
    float d = 1.0 + g * g - 2.0 * g * cosTheta;
    return (1.0 - g * g) / (4.0 * PI * d * sqrt(max(d, 1e-8)));
}

// Una direzione con densita' PhaseHG attorno a quella di arrivo: il peso fase / pdf vale 1
vec3 SamplePhaseHG(vec3 dir, float g, out float pdf) {
    float u1 = GetRandomFloat(), u2 = GetRandomFloat();
    float cosT;
    if(abs(g) < 1e-3)
        cosT = 1.0 - 2.0 * u1;
    else {
        float sq = (1.0 - g * g) / (1.0 + g - 2.0 * g * u1);
        cosT = clamp((1.0 + g * g - sq * sq) / (2.0 * g), -1.0, 1.0);
    }
    float sinT = sqrt(max(0.0, 1.0 - cosT * cosT));
    float phi = 2.0 * PI * u2;
    vec3 t, b;
    BuildBasis(dir, t, b);
    pdf = PhaseHG(cosT, g);
    return normalize(t * (sinT * cos(phi)) + b * (sinT * sin(phi)) + dir * cosT);
}

// Il tratto del raggio dentro il mezzo, fino a tMax (la prossima superficie). Se il raggio si
// ferma prima per uno scattering ritorna true con la distanza t; weight e' cio' che moltiplica il
// throughput: l'albedo all'evento (l'assorbimento lo pesa invece di chiudere il cammino) per
// l'assorbimento del vetro sul tratto percorso. Uniforme: distanza esponenziale esatta. Col
// rumore: delta tracking sul maggiorante.
bool SampleMedium(int medium, Ray ray, float tMax, out float t, out vec3 weight) {
    Material m = MediumMaterial(medium);
    vec3 absorption = medium >= 0 ? MediumAbsorption(m) : vec3(0.0);
    t = tMax;
    bool scattered = false;
    float majorant = MediumMajorant(medium, m);
    if(majorant > 0.0) {
        if(!Heterogeneous(medium, m)) {
            float s = -log(1.0 - GetRandomFloat()) / majorant;
            if(s < tMax) {
                t = s;
                scattered = true;
            }
        } else {
            float s = 0.0;
            for(int k = 0; k < 1024; k++) {
                s += -log(1.0 - GetRandomFloat()) / majorant;
                if(s >= tMax)
                    break;
                if(GetRandomFloat() * majorant < MediumDensity(medium, m, ray.Origin + ray.Direction * s)) {
                    t = s;
                    scattered = true;
                    break;
                }
            }
        }
    }
    weight = exp(-absorption * t);
    if(scattered)
        weight *= m.VolumeColor.rgb;
    return scattered;
}

// La Trasmittanza di un tratto lungo dist dentro il mezzo: esatta se uniforme, ratio tracking col
// rumore (stimatore senza bias, che non si azzera mai di colpo)
vec3 MediumTransmittance(int medium, vec3 origin, vec3 dir, float dist) {
    Material m = MediumMaterial(medium);
    vec3 tr = medium >= 0 ? exp(-MediumAbsorption(m) * dist) : vec3(1.0);
    float majorant = MediumMajorant(medium, m);
    if(majorant <= 0.0)
        return tr;
    if(!Heterogeneous(medium, m))
        return tr * exp(-majorant * dist);
    float ratio = 1.0, s = 0.0;
    for(int k = 0; k < 1024; k++) {
        s += -log(1.0 - GetRandomFloat()) / majorant;
        if(s >= dist)
            break;
        ratio *= 1.0 - MediumDensity(medium, m, origin + dir * s) / majorant;
        if(ratio < 1e-4)
            return vec3(0.0);
    }
    return tr * ratio;
}

// Il raggio d'ombra da origin a target (ADR 0028): la Trasmittanza dei mezzi che attraversa,
// passando i Confini; zero se una superficie vera (vetro compreso) lo ferma. Senza volumi nella
// scena e fuori da ogni mezzo e' il raggio d'ombra di sempre.
vec3 ShadowTransmittance(vec3 origin, vec3 target, MediumStack media) {
    vec3 toTarget = target - origin;
    float remaining = length(toTarget);
    if(remaining <= 1e-6)
        return vec3(1.0);
    vec3 dir = toTarget / remaining;
    if(hasVolumes == 0 && media.Count == 0)
        return Occluded(origin, dir, remaining) ? vec3(0.0) : vec3(1.0);

    vec3 tr = vec3(1.0);
    vec3 o = origin;
    for(int k = 0; k < 16; k++) {
        BoundaryHit hit = TraceBoundary(Ray(o, dir, 0.0), remaining);
        float segment = hit.T < 0.0 ? remaining : hit.T;
        int medium = TopMedium(media);
        if(medium != -1)
            tr *= MediumTransmittance(medium, o, dir, segment);
        if(hit.T < 0.0)
            return tr;
        if(!hit.Boundary)
            return vec3(0.0);
        CrossMediumAt(media, hit.Inside, hit.Medium);
        o += dir * (hit.T + 1e-3);
        remaining -= hit.T + 1e-3;
        if(remaining <= 1e-6 || all(lessThan(tr, vec3(1e-6))))
            return tr;
    }
    return tr;
}
