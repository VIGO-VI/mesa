#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <Metal/MTL4Compiler.h>
#import <Metal/MTL4LibraryDescriptor.h>
#import <Metal/MTL4LibraryFunctionDescriptor.h>
#import <Metal/MTL4MeshRenderPipeline.h>

static id<MTLLibrary> make_lib(id<MTL4Compiler> comp, NSString *src, NSError **err)
{
   MTLCompileOptions *opts = [MTLCompileOptions new];
   opts.languageVersion = MTLLanguageVersion3_0;
   MTL4LibraryDescriptor *d = [MTL4LibraryDescriptor new];
   d.source = src;
   d.options = opts;
   return [comp newLibraryWithDescriptor:d error:err];
}

int main(int argc, char **argv)
{
   @autoreleasepool {
      if (argc < 2) { fprintf(stderr, "usage: %s mesh.msl\n", argv[0]); return 2; }
      id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
      if (!dev) { fprintf(stderr, "no Metal device\n"); return 1; }
      printf("device: %s\n", [[dev name] UTF8String]);

      NSError *err = nil;
      id<MTL4Compiler> comp = [dev newCompilerWithDescriptor:[MTL4CompilerDescriptor new] error:&err];
      if (!comp) { fprintf(stderr, "compiler: %s\n", [[err localizedDescription] UTF8String]); return 1; }

      NSString *mesh_src = [NSString stringWithContentsOfFile:[NSString stringWithUTF8String:argv[1]]
                                                    encoding:NSUTF8StringEncoding error:&err];
      if (!mesh_src) { fprintf(stderr, "read: %s\n", [[err localizedDescription] UTF8String]); return 1; }

      id<MTLLibrary> mesh_lib = make_lib(comp, mesh_src, &err);
      if (!mesh_lib) { fprintf(stderr, "MESH LIBRARY: %s\n", [[err localizedDescription] UTF8String]); return 1; }
      printf("mesh library: ok\n");

      NSString *frag_src = @"#include <metal_stdlib>\nusing namespace metal;\n"
                            "fragment float4 frag_main() { return float4(1.0); }\n";
      id<MTLLibrary> frag_lib = make_lib(comp, frag_src, &err);
      if (!frag_lib) { fprintf(stderr, "FRAGMENT LIBRARY: %s\n", [[err localizedDescription] UTF8String]); return 1; }
      printf("fragment library: ok\n");

      MTL4LibraryFunctionDescriptor *mesh_f = [MTL4LibraryFunctionDescriptor new];
      mesh_f.name = @"main_entrypoint";
      mesh_f.library = mesh_lib;
      MTL4LibraryFunctionDescriptor *obj_f = nil;
      uint32_t object_threads = 0;
      if (argc > 2) {
         NSString *obj_src = [NSString stringWithContentsOfFile:[NSString stringWithUTF8String:argv[2]]
                                                       encoding:NSUTF8StringEncoding error:&err];
         if (!obj_src) { fprintf(stderr, "read object: %s\n", [[err localizedDescription] UTF8String]); return 1; }
         id<MTLLibrary> obj_lib = make_lib(comp, obj_src, &err);
         if (!obj_lib) { fprintf(stderr, "OBJECT LIBRARY: %s\n", [[err localizedDescription] UTF8String]); return 1; }
         printf("object library: ok\n");
         obj_f = [MTL4LibraryFunctionDescriptor new];
         obj_f.name = @"obj_main";
         obj_f.library = obj_lib;
         object_threads = 32;
      }

      MTL4LibraryFunctionDescriptor *frag_f = [MTL4LibraryFunctionDescriptor new];
      frag_f.name = @"frag_main";
      frag_f.library = frag_lib;

      MTL4MeshRenderPipelineDescriptor *d = [MTL4MeshRenderPipelineDescriptor new];
      d.meshFunctionDescriptor = mesh_f;
      d.fragmentFunctionDescriptor = frag_f;
      if (obj_f) d.objectFunctionDescriptor = obj_f;
      d.maxTotalThreadsPerObjectThreadgroup = object_threads;
      d.maxTotalThreadsPerMeshThreadgroup = 32;
      d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;

      err = nil;
      id<MTLRenderPipelineState> p =
         [comp newRenderPipelineStateWithDescriptor:d compilerTaskOptions:nil error:&err];
      if (!p) { fprintf(stderr, "PIPELINE FAILED: %s\n", [[err localizedDescription] UTF8String]); return 1; }
      printf("PIPELINE CREATED: max threads per threadgroup %lu\n",
             (unsigned long)[p maxTotalThreadsPerThreadgroup]);
      return 0;
   }
}
