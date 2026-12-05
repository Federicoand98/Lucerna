struct Ray {
    vec3 Origin;
    vec3 Direction;
    float t;
};

struct Sphere {
    vec4 Position;
    float Mat;
};

struct Quad {
	vec4 PositionLLC;
	vec4 U;
	vec4 V;
	float MaterialIndex;
	float Width;
	float Height;
};

struct MeshInfo {
    mat4 Transform;
    mat4 InvTransform;
    vec4 BoundsMin;   // AABB in world space
    vec4 BoundsMax;
    vec4 LocalMin;
    vec4 LocalMax;
    float FirstTriangle;
    float NumTriangles;
    float MaterialIndex;
    float NumOpaque;  // i primi NumOpaque triangoli sono la geometria opaca del BLAS, gli altri la mascherata
    vec4 Emitter;     // x = la sua voce nella light list, -1 = non emette (ADR 0025)
};

// Una casella della alias table dei triangoli emissivi di un'istanza (ADR 0025)
struct EmissiveSample {
    float Prob;
    int Triangle;
    int AliasTriangle;
    float Padding;
};

// Posizioni e normali sono in due buffer separati: le posizioni sono anche l'ingresso dei BLAS,
// le normali servono una sola volta sull'hit finale.
struct TrianglePosition {
    vec4 A;
    vec4 B;
    vec4 C;
};

struct TriangleNormal {
    vec4 NormalA;
    vec4 NormalB;
    vec4 NormalC;
};

// uv nel .xy; anche questo buffer e' freddo, letto solo sull'hit finale
struct TriangleUV {
    vec4 A;
    vec4 B;
    vec4 C;
};

struct Material {
    vec4 Color;
    float Roughness;
    float SpecularProbability;
    float RefractionRatio;
    float EmissiveStrenght;
    vec4 EmissiveColor;
	vec4 SpecularColor;
	float RefractionProbability;
	float RefractionRoughness;
	vec4 RefractionColor;
    float AlbedoTexture; // layer nel sampler2DArray, < 0 = nessuna texture
    float Checker;       // 0 = off, 1 = scacchiera UV, 2 = scacchiera world-space
    float CheckerScale;  // celle per unita' di UV (o di spazio, se world-space)
    float NoiseType;       // 0 = off, 1 = perlin, 2 = turbolenza, 3 = marmo
    float NoiseScale;      // frequenza in celle per unita' di mondo
    float NoiseBlend;      // 0 = albedo di base, 1 = solo rumore
    float NoiseOctaves;    // ottave della turbolenza
    float NoiseTurbulence; // peso della turbolenza nella fase del marmo
    vec4 NoiseColorA;
    vec4 NoiseColorB;
    float Metalness;     // 0 = dielettrico, 1 = metallo
    float SpecularTint;  // 0 = riflesso bianco, 1 = tinto verso base color (solo dielettrici)
    float NormalTexture;  // layer nel sampler2DArray DataTextures, < 0 = nessun normal map
    float NormalStrength; // scala la pendenza del normal map: 0 = piatto, 1 = come authored
    float NormalFlipY;    // 1 = canale verde invertito (convenzione DirectX)
    float AlphaTexture;   // layer in DataTextures (canale rosso), < 0 = alpha dell'albedo
    float AlphaCutoff;    // > 0 = mascherato: il raggio passa dove l'alpha e' sotto la soglia
    // Mappe PBR (issue #15): Roughness, Metalness e l'emissione sono fattori che le moltiplicano
    float RoughnessTexture; // layer in DataTextures (canale verde), < 0 = solo il fattore
    float MetallicTexture;  // layer in DataTextures (canale blu), < 0 = solo il fattore
    float EmissiveTexture;  // layer in AlbedoTextures (sRGB), < 0 = emissione uniforme
    // Il Mezzo (ADR 0028): estinzione scalare, albedo a colori, Henyey-Greenstein
    float VolumeDensity;
    float VolumeAnisotropy;
    vec4 VolumeColor;
    float VolumeOnly;       // 1 = nessuna superficie: un Confine
    float VolumeNoise;      // 1 = il rumore del materiale moltiplica la densita'
    // std430 arrotonda la struct a 240 byte (multiplo di 16): GpuMaterial ha il padding esplicito
};

// Emettitore per la Next Event Estimation. Deve combaciare con GPULight (Primitives.h).
// Per un quad U/V sono gli spigoli FISICI e area = |U x V| (precalcolati lato CPU), cosi'
// il campionamento e' q = P.xyz + s*U + t*V con s,t in [0,1].
struct Light {
    vec4 Emission;  // rgb = radianza, a = area
    vec4 P;         // sfera: centro.xyz + raggio(w) ; quad: LLC.xyz
    vec4 U;         // quad: spigolo U ; sfera: inutilizzato
    vec4 V;         // quad: spigolo V ; sfera: inutilizzato
    vec4 Normal;    // quad: normale ; sfera: inutilizzato
    ivec4 Meta;     // x = tipo (0 sfera, 1 quad, 2 Sole, 3 punto, 4 spot, 5 mesh), y = objType, z = objIndex, w = mesh: inizio della alias table
    vec4 Pick;      // ADR 0026: x = probabilita' di sceglierla, y/z = casella della alias table delle luci (Prob, Alias)
};

// Un'istanza di una griglia VDB (ADR 0028): deve combaciare con GpuVolume (GpuTypes.h)
struct Volume {
    mat4 InvTransform; // mondo -> spazio della griglia
    mat4 Transform;
    vec4 BoundsMin;    // la scatola della griglia, nel suo spazio
    vec4 BoundsMax;
    uint GridOffset;   // byte nel buffer delle griglie; 0xFFFFFFFF = non caricata
    float Material;
    float MaxValue;    // il valore piu' alto della griglia
    float Padding;
};

// Parametri del BSDF derivati dal materiale (nessun RNG): condivisi tra il sampling (BSDF)
// e la valutazione per una direzione arbitraria (EvalBsdf/CombinedPdf), cosi' la logica di
// selezione dei lobi non puo' divergere tra i due usi.
struct BsdfParams {
    vec3 baseColor;
    vec3 F0;
    float alpha;
    float metalness;
    float pSpec;   // prob. di scegliere il lobo speculare
    float pDiff;   // prob. di scegliere il lobo diffuso
    float pRefr;   // prob. di scegliere il lobo di rifrazione (delta)
    float refrRoughness; // RefractionRoughness per la mappa di roughness (issue #15)
};

struct HitInfo {
    float HitDistance;
    vec3 HitPosition;
    vec3 Normal;
    int ObjectIndex;
    int ObjectType;
    bool Inside;
    vec2 UV;
    int MaterialIndex; // materiale gia' risolto: per-triangolo sulle mesh, altrimenti dell'oggetto
    // Normal e' la normale di SHADING (liscia, col normal map se c'e'); GeoNormal quella della
    // superficie vera, orientata allo stesso modo: per le mesh la normale della faccia, per sfere e
    // quad la stessa di Normal. Gli offset dei raggi e il test d'orizzonte usano GeoNormal: la
    // normale di shading puo' puntare sotto la superficie vera (ADR 0007).
    vec3 GeoNormal;
    int Triangle; // il triangolo colpito di una mesh (indice nei buffer dei triangoli), -1 altrimenti
};
