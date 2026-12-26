CFLAGS=-O3 -march=native -Wall -Wextra -Wno-misleading-indentation
all: baobab bench/bureau study/codecs
baobab: src/baobab.c
	$(CC) $(CFLAGS) $< -o $@ -llz4 -lm
bench/bureau: bench/bureau.c
	$(CC) $(CFLAGS) $< -o $@ -lm -lpthread
study/codecs: study/codecs.c
	$(CC) $(CFLAGS) $< -o $@ -llz4 -lzstd -lm

# Couche Vulkan pour les jeux : make jeux && make installer-jeux (sans root)
COUCHES=$(HOME)/.local/share/vulkan/implicit_layer.d
jeux: jeux/libbaobab_textures.so
jeux/libbaobab_textures.so: jeux/couche.cpp
	$(CXX) -std=c++17 -O2 -Wall -Wextra -fPIC -shared -fvisibility=hidden -static-libstdc++ -static-libgcc $< -o $@
installer-jeux: jeux
	mkdir -p $(COUCHES)
	cp jeux/libbaobab_textures.so jeux/VkLayer_baobab_textures.json $(COUCHES)/
retirer-jeux:
	rm -f $(COUCHES)/libbaobab_textures.so $(COUCHES)/VkLayer_baobab_textures.json
jeux/essai: jeux/essai.cpp jeux/essai.vert jeux/essai.frag
	for e in vert frag; do glslc -O jeux/essai.$$e -mfmt=num -o jeux/essai.$$e.num && \
	  { echo "static const uint32_t essai_$$e[] = {"; cat jeux/essai.$$e.num; echo "};"; } > jeux/essai.$$e.h || exit 1; done
	$(CXX) -std=c++17 -O2 -Wno-missing-field-initializers jeux/essai.cpp -o $@ -lvulkan
essai-jeux: jeux jeux/essai
	jeux/essai.sh

clean:
	rm -f baobab bench/bureau study/codecs jeux/libbaobab_textures.so jeux/essai jeux/essai.*.num jeux/essai.*.h
.PHONY: all jeux installer-jeux retirer-jeux essai-jeux clean
