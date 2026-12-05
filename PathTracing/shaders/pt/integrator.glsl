// Punto uniforme nel disco unitario (mappatura concentrica polare, niente rejection).
vec2 RandomInUnitDisk() {
    float r = sqrt(GetRandomFloat());
    float theta = 2.0 * PI * GetRandomFloat();
    return r * vec2(cos(theta), sin(theta));
}


vec3 PerPixel(vec2 ndc) {
    Ray ray = CalculateRayFromCamera(inverseProjection, inverseView, cameraPosition, ndc);

    // Depth of field, modello thin-lens. Il raggio pinhole parte dal centro camera; con
    // apertura > 0 lo faccio partire da un punto sul disco della lente e lo ripunto verso
    // il punto di fuoco (a focusDistance lungo il raggio pinhole). Ogni campione pesca un
    // punto diverso della lente: mediandoli nasce lo sfocato. Va SOLO qui, nel raggio di
    // render: il picking e il BVH debug restano pinhole (altrimenti il pick sarebbe impreciso).
    if(apertureRadius > 0.0) {
        vec3 focusPoint = ray.Origin + ray.Direction * focusDistance;

        // assi camera in world space: colonne dell'inversa della view
        vec3 right = normalize(vec3(inverseView[0]));
        vec3 up    = normalize(vec3(inverseView[1]));

        vec2 lens = apertureRadius * RandomInUnitDisk();
        vec3 origin = ray.Origin + right * lens.x + up * lens.y;

        ray = Ray(origin, normalize(focusPoint - origin), 0);
    }

    Material material;
    vec3 light = vec3(0.0);          // radianza accumulata lungo il cammino
    vec3 throughput = vec3(1.0);     // prodotto dei pesi BSDF (e RR) fin qui

    // Stato per la MIS sull'emissione: quando un raggio BSDF cade su un emettitore, il suo
    // contributo va pesato contro la pdf che il light sampling avrebbe avuto DAL VERTICE
    // PRECEDENTE. Il raggio camera si comporta come una sorgente delta (peso 1).
    float prevPdfBsdf = 0.0;
    bool  prevDelta = true;
    vec3  prevPos = ray.Origin;

    // I mezzi in cui si trova il raggio (ADR 0028), a partire da quelli che contengono la camera
    MediumStack media = CameraMedia(ray.Origin);

    // i conta i vertici del cammino (superfici e scattering nei mezzi); attraversare un Confine
    // non e' un vertice, e ne bastano un numero limitato per cammino
    int crossings = 0;
    for(int i = 0; i < rayDepth; i++) {
        HitInfo hit = TraceRay(ray, i == 0 ? 0.0 : SECONDARY_TEXTURE_LOD);

        // Dentro un mezzo il raggio puo' fermarsi prima della superficie: un evento di scattering
        // (ADR 0028). La fase sceglie la nuova direzione e la NEE la valuta al posto del BSDF.
        int medium = TopMedium(media);
        if(medium != -1) {
            float tScatter; vec3 mediumWeight;
            bool scattered = SampleMedium(medium, ray, hit.HitDistance < 0.0 ? 100000.0 : hit.HitDistance, tScatter, mediumWeight);
            throughput *= mediumWeight;
            if(scattered) {
                vec3 p = ray.Origin + ray.Direction * tScatter;
                Material mm = MediumMaterial(medium);
                float g = mm.VolumeAnisotropy;
                // Dentro un vetro (vetro torbido, giada) un raggio d'ombra trova sempre la superficie
                // del vetro, che lo ferma: la NEE non porta niente. Si salta, e il passo conta come
                // delta per la MIS, cosi' una luce trovata dalla fase ha peso pieno.
                bool enclosed = medium >= 0 && mm.RefractionProbability > 0.0;
                if(numLights > 0 && i + 1 < rayDepth && !enclosed) {
                    vec3 wi; float dist; vec3 Lrad; float pdfLight; bool deltaLight; vec3 target;
                    if(SampleLight(p, wi, dist, Lrad, pdfLight, deltaLight, target) && pdfLight > 1e-8) {
                        float phase = PhaseHG(dot(ray.Direction, wi), g);
                        vec3 tr = ShadowTransmittance(p, target, media);
                        if(any(greaterThan(tr, vec3(0.0)))) {
                            float w = deltaLight ? 1.0 : pdfLight / (pdfLight + phase);
                            light += throughput * phase * tr * Lrad / pdfLight * w;
                        }
                    }
                }
                float pdfPhase;
                vec3 dir = SamplePhaseHG(ray.Direction, g, pdfPhase);
                ray = Ray(p, dir, 0.0);
                prevPdfBsdf = pdfPhase;
                prevDelta = enclosed;
                prevPos = p;
                float rr = min(max(throughput.x, max(throughput.y, throughput.z)), 1.0);
                if(rr <= 0.0 || GetRandomFloat() > rr)
                    break;
                throughput *= 1.0 / rr;
                continue;
            }
        }

        if(hit.HitDistance < 0.0) {
            // L'ambiente non e' nel set NEE (sfondo uniforme -> campionarlo non aiuta): peso 1.
            // EnvironmentMapping: la cubemap, altrimenti il colore piatto di BackgroundColor.
            vec3 envRadiance = EnvironmentMapping
                ? textureLod(SamplerEnvironment, ray.Direction, 0.0).rgb
                : BackgroundColor;
            light += envRadiance * throughput;

            // Il Sole visto da un raggio BSDF (ADR 0006): stessa MIS degli altri Emitter. Dopo un
            // lobo delta, o con la NEE spenta, la NEE non poteva trovarlo: peso 1.
            if(sunRadiance.w > 0.0 && dot(ray.Direction, sunDirection.xyz) >= sunDirection.w) {
                float w = 1.0;
                if(!prevDelta && numLights > 0) {
                    float pdfL = sunPick / sunRadiance.w;
                    w = prevPdfBsdf / (prevPdfBsdf + pdfL);
                }
                light += sunRadiance.rgb * throughput * w;
            }
            break;
        }

        // Materiale gia' risolto in HandleHit (per-triangolo sulle mesh). Il clamp protegge
        // da indici fuori range, es. un MTL malformato in un OBJ multi-materiale.
        material = Materials[clamp(hit.MaterialIndex, 0, numMaterials - 1)];

        // Un Confine non e' una superficie: il raggio lo attraversa dritto e cambia solo mezzo
        if(IsBoundary(hit)) {
            CrossMedium(media, hit);
            ray.Origin = BeyondBoundary(hit, ray.Direction);
            if(++crossings > 64)
                break;
            i--; // non e' un vertice del cammino
            continue;
        }

        // L'assorbimento dentro il vetro e' nel suo mezzo, applicato sul tratto qui sopra (il
        // Beer-Lambert di prima, ADR 0028): qui resta da girare le normali verso l'interno
        if(hit.Inside) {
            hit.Normal *= -1.0;
            hit.GeoNormal *= -1.0;
        }

        vec3 N = hit.Normal;
        vec3 V = -ray.Direction;

        // (1) EMISSIONE della superficie, pesata in MIS. Senza NEE (numLights==0 o vertice
        //     dopo un lobo delta) il peso e' 1 e il comportamento coincide con quello storico.
        if(material.EmissiveStrenght > 0.0) {
            vec3 Le = SampleEmission(material, hit.UV, i == 0 ? 0.0 : SECONDARY_TEXTURE_LOD);
            float w = 1.0;
            if(!prevDelta && numLights > 0) {
                float pdfL = LightPdfToward(prevPos, hit);
                float sum = prevPdfBsdf + pdfL;
                w = (sum > 0.0) ? prevPdfBsdf / sum : 1.0;
            }
            light += Le * throughput * w;
        }

        // Un solo calcolo per vertice, condiviso da NEE e sampling: l'albedo puo' costare una
        // texture fetch piu' fino a 8 ottave di rumore.
        BsdfParams pr = GetBsdfParams(hit, material, i == 0 ? 0.0 : SECONDARY_TEXTURE_LOD);

        // (2) NEE: campiona una luce e aggiungi il contributo diretto (solo superfici esterne;
        //     dentro un mezzo la rifrazione all'uscita renderebbe il sample errato). Non
        //     all'ultimo vertice: il raggio BSDF che e' la sua meta' nella MIS non si traccia
        //     piu', e la NEE da sola aggiungerebbe una parte di path lunghi rayDepth + 1 che con
        //     la NEE spenta non ci sono (NEE accesa e spenta stimerebbero due integrali diversi).
        if(numLights > 0 && !hit.Inside && i + 1 < rayDepth) {
            vec3 wi; float dist; vec3 Lrad; float pdfLight; bool deltaLight; vec3 target;
            if(SampleLight(hit.HitPosition, wi, dist, Lrad, pdfLight, deltaLight, target) && pdfLight > 1e-8) {
                // La luce deve stare sopra anche la superficie vera, non solo sopra la normale di
                // shading (liscia o col normal map): altrimenti illuminerebbe da sotto (ADR 0007).
                if(dot(N, wi) > 0.0 && dot(hit.GeoNormal, wi) > 0.0) {
                    vec3 f; float pdfBsdfDir;
                    EvalBsdf(pr, N, V, wi, f, pdfBsdfDir);
                    if(any(greaterThan(f, vec3(0.0)))) {
                        // dall'origine spostata al punto staccato dall'emettitore (ShadowTarget): il
                        // segmento non tocca ne' la superficie di partenza ne' l'emettitore stesso
                        vec3 sorigin = hit.HitPosition + hit.GeoNormal * 0.001;
                        vec3 toTarget = target - sorigin;
                        float shadowDist = length(toTarget);
                        // la Trasmittanza dei mezzi attraversati; senza volumi e' 0 o 1 (ADR 0028)
                        vec3 tr = shadowDist > 1e-6 ? ShadowTransmittance(sorigin, target, media) : vec3(0.0);
                        if(any(greaterThan(tr, vec3(0.0)))) {
                            // una luce delta la trova solo la NEE: niente da bilanciare
                            float w = deltaLight ? 1.0 : pdfLight / (pdfLight + pdfBsdfDir);
                            vec3 direct = throughput * f * dot(N, wi) * Lrad / pdfLight * w;
                            light += hasVolumes != 0 ? direct * tr : direct;
                        }
                    }
                }
            }
        }

        // (3) Campiona il BSDF -> prossima direzione. Il peso e' gia' BRDF*cos/pdf.
        float pdfBsdf; bool delta;
        vec3 bsdfWeight = BSDF(ray, hit, material, pr, pdfBsdf, delta);

        throughput *= bsdfWeight;

        // Una rifrazione attraversa la superficie: il raggio entra nel mezzo dell'oggetto o ne esce
        if(HasMedium(material) && dot(ray.Origin - hit.HitPosition, hit.GeoNormal) < 0.0)
            CrossMedium(media, hit);

        // Una direzione sopra la normale di shading ma sotto la superficie vera attraverserebbe
        // la geometria: il cammino si chiude (ADR 0007). Succede col normal map e con le normali
        // lisce delle mesh; una rifrazione va sotto anche la normale di shading e non e' toccata.
        if(dot(ray.Direction, N) > 0.0 && dot(ray.Direction, hit.GeoNormal) <= 0.0)
            break;
        prevPdfBsdf = pdfBsdf;
        prevDelta = delta;
        prevPos = hit.HitPosition;

        // Russian Roulette: i cammini a basso throughput vengono terminati e i sopravvissuti
        // reintegrano l'energia persa. p e' una PROBABILITA': va limitata a 1, altrimenti con
        // throughput > 1 (es. il peso F/pSpec ai bordi radenti) il cammino sopravvive sempre
        // ma viene comunque diviso per p, perdendo energia.
        {
            float p = min(max(throughput.x, max(throughput.y, throughput.z)), 1.0);
            if(p <= 0.0 || GetRandomFloat() > p)
                break;
            throughput *= 1.0 / p;
        }
    }

    return light;
}
